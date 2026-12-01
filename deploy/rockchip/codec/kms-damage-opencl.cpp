// Optional pixel comparison for ARM GPUs that can import a linear DRM DMA-BUF.
#define CL_TARGET_OPENCL_VERSION 120
#include <CL/cl.h>
#include <CL/cl_ext.h>
#include <sys/stat.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

namespace {
const char *kernelSource = R"CLC(
__kernel void damage(__global const uint *src, __global uint *previous, __global uchar *tiles,
                     int pitch, int offset, int sw, int sh, int w, int h) {
    int tx=get_global_id(0), ty=get_global_id(1), changed=0;
    for (int y=ty*4; y<min(h,(ty+1)*4); ++y) {
        int start=tx*8;
        if (sw==2*w && sh==2*h && start+8<=w) {
            __global const uint *s=src+2*y*pitch+offset+2*start;
            uint8 a=vload8(0,s), b=vload8(1,s);
            uint8 pixels=(uint8)(a.s0246,b.s0246) & (uint8)(0x00ffffffU);
            __global uint *dst=previous+y*w+start;
            if(any(pixels!=vload8(0,dst))) { vstore8(pixels,0,dst); changed=1; }
        } else {
            int row=(y*sh/h)*pitch+offset;
            for (int x=start; x<min(w,start+8); ++x) {
                uint pixel=src[row+x*sw/w] & 0x00ffffffU;
                if(pixel!=previous[y*w+x]) { previous[y*w+x]=pixel; changed=1; }
            }
        }
    }
    tiles[ty*get_global_size(0)+tx]=changed;
}
)CLC";

struct Imported {
    unsigned fbId = 0;
    dev_t device = 0;
    ino_t inode = 0;
    size_t length = 0;
    cl_mem buffer = nullptr;
};
struct Scanner {
    int w, h, sw, sh;
    const size_t grid[2];
    std::vector<unsigned char> tiles;
    cl_context context = nullptr;
    cl_command_queue queue = nullptr;
    cl_kernel kernel = nullptr;
    cl_event pending = nullptr;
    cl_program program = nullptr;
    cl_mem previous = nullptr, flags = nullptr;
    decltype(&clImportMemoryARM) import = nullptr;
    std::array<Imported, 8> cached{};
    size_t slot = 0;
    Scanner(int w, int h, int sw, int sh)
        : w(w), h(h), sw(sw), sh(sh), grid{size_t(w + 7) / 8, size_t(h + 3) / 4},
          tiles(grid[0] * grid[1]) {}
    ~Scanner() {
        if (queue)
            clFinish(queue); // tiles must outlive an asynchronous readback.
        if (pending)
            clReleaseEvent(pending);
        for (auto &entry : cached)
            if (entry.buffer)
                clReleaseMemObject(entry.buffer);
        if (flags)
            clReleaseMemObject(flags);
        if (previous)
            clReleaseMemObject(previous);
        if (kernel)
            clReleaseKernel(kernel);
        if (program)
            clReleaseProgram(program);
        if (queue)
            clReleaseCommandQueue(queue);
        if (context)
            clReleaseContext(context);
    }
    bool initialize() {
        cl_uint count = 0;
        if (clGetPlatformIDs(0, nullptr, &count) != CL_SUCCESS || !count)
            return false;
        std::vector<cl_platform_id> platforms(count);
        if (clGetPlatformIDs(count, platforms.data(), nullptr) != CL_SUCCESS)
            return false;
        cl_device_id device = nullptr;
        for (auto platform : platforms) {
            cl_device_id candidate = nullptr;
            if (clGetDeviceIDs(platform, CL_DEVICE_TYPE_GPU, 1, &candidate, nullptr) != CL_SUCCESS)
                continue;
            size_t length = 0;
            if (clGetDeviceInfo(candidate, CL_DEVICE_EXTENSIONS, 0, nullptr, &length) != CL_SUCCESS ||
                !length)
                continue;
            std::vector<char> extensions(length);
            if (clGetDeviceInfo(candidate, CL_DEVICE_EXTENSIONS, length, extensions.data(), nullptr) !=
                    CL_SUCCESS ||
                !std::strstr(extensions.data(), "cl_arm_import_memory_dma_buf"))
                continue;
            import = reinterpret_cast<decltype(import)>(
                clGetExtensionFunctionAddressForPlatform(platform, "clImportMemoryARM"));
            if (import) {
                device = candidate;
                break;
            }
        }
        if (!device)
            return false;
        cl_int error = 0;
        context = clCreateContext(nullptr, 1, &device, nullptr, nullptr, &error);
        if (!context)
            return false;
        queue = clCreateCommandQueue(context, device, 0, &error);
        if (!queue)
            return false;
        program = clCreateProgramWithSource(context, 1, &kernelSource, nullptr, &error);
        if (!program ||
            clBuildProgram(program, 1, &device, "-cl-std=CL1.2", nullptr, nullptr) != CL_SUCCESS)
            return false;
        kernel = clCreateKernel(program, "damage", &error);
        if (!kernel)
            return false;
        previous = clCreateBuffer(context, CL_MEM_READ_WRITE, size_t(w) * h * 4, nullptr, &error);
        flags = clCreateBuffer(context, CL_MEM_WRITE_ONLY, tiles.size(), nullptr, &error);
        if (!flags || !previous)
            return false;
        const cl_uint zero = 0;
        return clEnqueueFillBuffer(queue, previous, &zero, sizeof(zero), 0, size_t(w) * h * 4, 0,
                                   nullptr, nullptr) == CL_SUCCESS;
    }
    cl_mem framebuffer(int fd, unsigned fbId, size_t length) {
        struct stat st{};
        if (fstat(fd, &st))
            return nullptr;
        for (const auto &e : cached)
            if (e.buffer && e.fbId == fbId && e.device == st.st_dev && e.inode == st.st_ino &&
                e.length == length)
                return e.buffer;
        const cl_import_properties_arm properties[] = {CL_IMPORT_TYPE_ARM, CL_IMPORT_TYPE_DMA_BUF_ARM,
                                                       CL_IMPORT_DMA_BUF_DATA_CONSISTENCY_WITH_HOST_ARM,
                                                       CL_TRUE, 0};
        cl_int status;
        auto buffer = import(context, CL_MEM_READ_ONLY, properties, &fd, length, &status);
        if (!buffer || status != CL_SUCCESS)
            return nullptr;
        auto &e = cached[slot++ % cached.size()];
        if (e.buffer)
            clReleaseMemObject(e.buffer);
        e = {fbId, st.st_dev, st.st_ino, length, buffer};
        return buffer;
    }
    bool submit(int fd, unsigned fbId, size_t length, int pitch, int offset) {
        if (pitch % 4 || offset % 4)
            return false;
        pitch /= 4;
        offset /= 4;
        auto src = framebuffer(fd, fbId, length);
        if (!src)
            return false;
        auto arg = [this](cl_uint i, const auto &value) {
            return clSetKernelArg(kernel, i, sizeof(value), &value) == CL_SUCCESS;
        };
        if (!arg(0, src) || !arg(1, previous) || !arg(2, flags) || !arg(3, pitch) || !arg(4, offset) ||
            !arg(5, sw) || !arg(6, sh) || !arg(7, w) || !arg(8, h))
            return false;
        if (clEnqueueNDRangeKernel(queue, kernel, 2, nullptr, grid, nullptr, 0, nullptr, nullptr) !=
                CL_SUCCESS ||
            clEnqueueReadBuffer(queue, flags, CL_FALSE, 0, tiles.size(), tiles.data(), 0, nullptr,
                                &pending) != CL_SUCCESS)
            return false;
        return clFlush(queue) == CL_SUCCESS;
    }
    bool scan(int fd, unsigned fbId, size_t length, int pitch, int offset, int submitNew, int rect[4]) {
        rect[0] = w;
        rect[1] = h;
        rect[2] = rect[3] = 0;
        if (!pending)
            return !submitNew || submit(fd, fbId, length, pitch, offset);
        cl_int status = 0;
        if (clGetEventInfo(pending, CL_EVENT_COMMAND_EXECUTION_STATUS, sizeof(status), &status,
                           nullptr) != CL_SUCCESS ||
            status < 0)
            return false;
        if (status != CL_COMPLETE)
            return true;
        clReleaseEvent(pending);
        pending = nullptr;
        int left = w, top = h, right = 0, bottom = 0;
        for (size_t y = 0; y < grid[1]; ++y) {
            const auto *row = tiles.data() + y * grid[0];
            const auto *first = static_cast<const unsigned char *>(std::memchr(row, 1, grid[0]));
            if (!first)
                continue;
            size_t last = grid[0] - 1;
            while (!row[last])
                --last;
            left = std::min(left, int(first - row) * 8);
            right = std::max(right, int(last + 1) * 8);
            top = std::min(top, int(y) * 4);
            bottom = std::max(bottom, int(y + 1) * 4);
        }
        rect[0] = left;
        rect[1] = top;
        rect[2] = std::min(right, w);
        rect[3] = std::min(bottom, h);
        return !submitNew || submit(fd, fbId, length, pitch, offset);
    }
};
} // namespace
extern "C" void *rk_damage_create(int w, int h, int sw, int sh) {
    try {
        std::unique_ptr<Scanner> scanner(new Scanner(w, h, sw, sh));
        if (scanner->initialize())
            return scanner.release();
    } catch (...) {
    }
    return nullptr;
}
extern "C" int rk_damage_scan(void *state, int fd, unsigned fbId, size_t size, int pitch, int offset,
                              int submitNew, int rect[4]) {
    return static_cast<Scanner *>(state)->scan(fd, fbId, size, pitch, offset, submitNew, rect);
}
extern "C" void rk_damage_destroy(void *state) { delete static_cast<Scanner *>(state); }
