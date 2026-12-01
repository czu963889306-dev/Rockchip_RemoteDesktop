// Progressive updates from a linear DRM primary plane. The video stream remains
// available for large changes and unsupported framebuffer layouts.
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>
#include <linux/dma-buf.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/mman.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <unistd.h>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <algorithm>
#include <array>
#include <stdexcept>
#include <vector>
#include <jpeglib.h>

using Pixel = uint32_t;
using Bytes = std::vector<unsigned char>;
static constexpr int Tile = 16;
static int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

struct Rect {
    int x0, y0, x1, y1;
    bool empty() const { return x1 <= x0 || y1 <= y0; }
    int area() const { return empty() ? 0 : (x1 - x0) * (y1 - y0); }
    void include(int x, int y, int right, int bottom) {
        x0 = std::min(x0, x);
        y0 = std::min(y0, y);
        x1 = std::max(x1, right);
        y1 = std::max(y1, bottom);
    }
};

struct Mapping {
    uint32_t id = 0, pitch = 0, offset = 0;
    int fd = -1;
    size_t length = 0;
    unsigned char *address = nullptr;
    bool swapRB = false;
    ~Mapping() { clear(); }
    void clear() {
        if (address)
            munmap(address, length);
        if (fd >= 0)
            close(fd);
        address = nullptr;
        fd = -1;
        id = 0;
    }
    void load(int card, uint32_t fb, int width, int height) {
        clear();
        drmModeFB2 *f = drmModeGetFB2(card, fb);
        if (!f)
            throw std::runtime_error("framebuffer disappeared");
        const bool bgra =
            f->pixel_format == DRM_FORMAT_XRGB8888 || f->pixel_format == DRM_FORMAT_ARGB8888;
        const bool rgba =
            f->pixel_format == DRM_FORMAT_XBGR8888 || f->pixel_format == DRM_FORMAT_ABGR8888;
        const bool valid =
            (bgra || rgba) && int(f->width) == width && int(f->height) == height &&
            f->pitches[0] >= f->width * 4 && f->pitches[0] <= 1024 * 1024 &&
            (!(f->flags & DRM_MODE_FB_MODIFIERS) || f->modifier == DRM_FORMAT_MOD_LINEAR);
        bool exported = valid && drmPrimeHandleToFD(card, f->handles[0], DRM_CLOEXEC, &fd) == 0;
        offset = f->offsets[0];
        pitch = f->pitches[0];
        swapRB = bgra;
        length = size_t(offset) + size_t(pitch) * height;
        for (int i = 0; i < 4; i++) {
            if (!f->handles[i])
                continue;
            bool unique = true;
            for (int j = 0; j < i; j++)
                if (f->handles[j] == f->handles[i])
                    unique = false;
            if (unique)
                drmCloseBufferHandle(card, f->handles[i]);
        }
        drmModeFreeFB2(f);
        if (!exported)
            throw std::runtime_error("unsupported scanout format or geometry");
        void *map = mmap(nullptr, length, PROT_READ, MAP_SHARED, fd, 0);
        if (map == MAP_FAILED)
            throw std::runtime_error("scanout is not CPU-mappable");
        address = static_cast<unsigned char *>(map);
        id = fb;
    }
    void sync(uint64_t dir) const {
        dma_buf_sync s{dir | DMA_BUF_SYNC_READ};
        int result;
        do {
            result = ioctl(fd, DMA_BUF_IOCTL_SYNC, &s);
        } while (result < 0 && errno == EINTR);
        if (result)
            throw std::runtime_error("DMA synchronization failed");
    }
    const Pixel *row(int y) const {
        return reinterpret_cast<const Pixel *>(address + offset + size_t(y) * pitch);
    }
    Pixel color(Pixel value) const {
        if (swapRB)
            value = (value & 0xff00) | ((value & 255) << 16) | ((value >> 16) & 255);
        return value | 0xff000000U;
    }
};

class GpuDamage {
    void *library = nullptr, *state = nullptr;
    using Create = void *(*)(int, int, int, int);
    using Scan = int (*)(void *, int, unsigned, size_t, int, int, int, int *);
    using Destroy = void (*)(void *);
    Scan scanPixels = nullptr;
    Destroy destroy = nullptr;

  public:
    GpuDamage(int w, int h, int sw, int sh) {
        const char *path = getenv("QTRD_RK_DAMAGE_LIBRARY");
        if (!path || !(library = dlopen(path, RTLD_NOW | RTLD_LOCAL)))
            return;
        auto create = reinterpret_cast<Create>(dlsym(library, "rk_damage_create"));
        scanPixels = reinterpret_cast<Scan>(dlsym(library, "rk_damage_scan"));
        destroy = reinterpret_cast<Destroy>(dlsym(library, "rk_damage_destroy"));
        if (create && scanPixels && destroy)
            state = create(w, h, sw, sh);
        if (state)
            fprintf(stderr, "Mali OpenCL desktop damage detection enabled\n");
    }
    ~GpuDamage() {
        disable();
        if (library)
            dlclose(library);
    }
    bool active() const { return state != nullptr; }
    void disable() {
        if (state) {
            destroy(state);
            state = nullptr;
        }
    }
    bool scan(const Mapping &m, bool submit, Rect &r) {
        int bounds[4];
        if (!scanPixels(state, m.fd, m.id, m.length, m.pitch, m.offset, submit, bounds)) {
            fprintf(stderr, "OpenCL framebuffer comparison unavailable; resuming CPU scan\n");
            disable();
            return false;
        }
        r = {bounds[0], bounds[1], bounds[2], bounds[3]};
        return true;
    }
};

static int streamFd = STDOUT_FILENO;
static void writeAll(const void *buf, size_t size) {
    const auto *p = static_cast<const char *>(buf);
    while (size) {
        ssize_t n = write(streamFd, p, size);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            throw std::runtime_error("viewer closed");
        p += n;
        size -= n;
    }
}

static Bytes jpeg(const Pixel *src, int stride, int width, int height) {
    jpeg_compress_struct enc{};
    jpeg_error_mgr err{};
    enc.err = jpeg_std_error(&err);
    jpeg_create_compress(&enc);
    unsigned char *out = nullptr;
    unsigned long length = 0;
    jpeg_mem_dest(&enc, &out, &length);
    enc.image_width = width;
    enc.image_height = height;
    enc.input_components = 4;
    enc.in_color_space = JCS_EXT_RGBA;
    jpeg_set_defaults(&enc);
    jpeg_set_quality(&enc, 88, TRUE);
    jpeg_start_compress(&enc, TRUE);
    while (enc.next_scanline < enc.image_height) {
        auto row = reinterpret_cast<JSAMPROW>(const_cast<Pixel *>(src + enc.next_scanline * stride));
        jpeg_write_scanlines(&enc, &row, 1);
    }
    jpeg_finish_compress(&enc);
    Bytes result(out, out + length);
    free(out);
    jpeg_destroy_compress(&enc);
    return result;
}

class Desktop {
    const int w, h, sw, sh;
    std::vector<Pixel> reference, grid;
    std::vector<int> xs, ys;
    int nextRow = 0;
    void send(unsigned type, const Rect &r, const Bytes &b = {}) const {
        uint32_t header[] = {htonl(b.size()), htonl(type), htonl(w),           htonl(h),
                             htonl(r.x0),     htonl(r.y0), htonl(r.x1 - r.x0), htonl(r.y1 - r.y0)};
        writeAll(header, sizeof(header));
        if (!b.empty())
            writeAll(b.data(), b.size());
    }

  public:
    Desktop(int width, int height, int sourceW, int sourceH)
        : w(width), h(height), sw(sourceW), sh(sourceH), reference(size_t(w) * h),
          grid(size_t((w + Tile - 1) / Tile) * ((h + Tile - 1) / Tile)), xs(w), ys(h) {
        for (int x = 0; x < w; x++)
            xs[x] = int(int64_t(x) * sw / w);
        for (int y = 0; y < h; y++)
            ys[y] = int(int64_t(y) * sh / h);
    }
    Rect coarse(const Mapping &m) {
        Rect r{w, h, 0, 0};
        size_t i = 0;
        for (int y = Tile / 2; y < h; y += Tile) {
            const Pixel *row = m.row(ys[y]);
            for (int x = Tile / 2; x < w; x += Tile, i++) {
                Pixel c = m.color(row[xs[x]]);
                if (c == grid[i])
                    continue;
                grid[i] = c;
                r.include(std::max(0, x - Tile), std::max(0, y - Tile), std::min(w, x + Tile),
                          std::min(h, y + Tile));
            }
        }
        return r;
    }
    Rect exactBand(const Mapping &m, int rows) {
        Rect r{w, h, 0, 0};
        int end = std::min(h, nextRow + rows);
        for (int y = nextRow; y < end; y++) {
            const Pixel *a = m.row(ys[y]), *b = reference.data() + size_t(y) * w;
            for (int x = 0; x < w;) {
                int count = std::min(16, w - x);
                Pixel diff = 0;
                if (sw == w * 2 && count == 16)
                    for (int j = 0; j < 16; j++)
                        diff |= m.color(a[2 * (x + j)]) ^ b[x + j];
                else if (sw == w && count == 16)
                    for (int j = 0; j < 16; j++)
                        diff |= m.color(a[x + j]) ^ b[x + j];
                else
                    for (int j = 0; j < count; j++)
                        diff |= m.color(a[xs[x + j]]) ^ b[x + j];
                if (diff)
                    r.include(x, y, x + count, y + 1);
                x += count;
            }
        }
        nextRow = end == h ? 0 : end;
        return r;
    }
    void copy(const Mapping &m, const Rect &r) {
        for (int y = r.y0; y < r.y1; y++) {
            const Pixel *a = m.row(ys[y]);
            Pixel *dst = reference.data() + size_t(y) * w;
            for (int x = r.x0; x < r.x1; x++)
                dst[x] = m.color(a[xs[x]]);
        }
    }
    void publish(const Rect &r) const {
        int width = r.x1 - r.x0, height = r.y1 - r.y0;
        const Pixel *src = reference.data() + size_t(r.y0) * w + r.x0;
        if (r.area() > 100000) {
            send(1, r, jpeg(src, w, width, height));
            return;
        }
        // Flat fills and text often take much less bandwidth as short color runs.
        Bytes runs;
        size_t rawSize = size_t(r.area()) * 4;
        for (int y = 0; y < height && runs.size() < rawSize; y++) {
            const Pixel *row = src + y * w;
            for (int x = 0; x < width;) {
                int start = x++;
                Pixel c = row[start];
                while (x < width && row[x] == c)
                    x++;
                unsigned count = x - start;
                runs.push_back(count >> 8);
                runs.push_back(count & 255);
                runs.push_back(c & 255);
                runs.push_back((c >> 8) & 255);
                runs.push_back((c >> 16) & 255);
            }
        }
        if (runs.size() < rawSize) {
            send(3, r, runs);
            return;
        }
        Bytes raw(rawSize);
        for (int y = 0; y < height; y++)
            memcpy(raw.data() + size_t(y) * width * 4, src + y * w, width * 4);
        send(0, r, raw);
    }
    void signal(unsigned type) const { send(type, {0, 0, 0, 0}); }
};

static void run(const char *card, uint32_t plane, int sw, int sh, int w, int h) {
    int fd = open(card, O_RDWR | O_CLOEXEC);
    if (fd < 0)
        throw std::runtime_error("cannot open display card");
    drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
    std::array<Mapping, 8> cache{};
    Desktop desk(w, h, sw, sh);
    GpuDamage gpu(w, h, sw, sh);
    size_t slot = 0;
    bool full = true, busy = false;
    int64_t lastBusy = 0, lastChange = nowMs(), heartbeat = 0, lastVerify = 0, lastScan = 0;
    uint32_t lastFb = 0;
    bool verifyNext = false, sawPageFlip = false;
    int verifyRows = 0;
    int64_t lastSweep = 0, lastGpu = 0, inputUntil = 0;
    while (true) {
        int64_t now = nowMs();
        char inputHints[128];
        const auto hints = recv(STDIN_FILENO, inputHints, sizeof(inputHints), MSG_DONTWAIT);
        if (hints == 0)
            return;
        if (hints > 0)
            inputUntil = now + 85;
        drmModePlane *p = drmModeGetPlane(fd, plane);
        uint32_t id = p ? p->fb_id : 0;
        if (p)
            drmModeFreePlane(p);
        if (!id)
            throw std::runtime_error("display plane disabled");
        const bool flipped = id != lastFb;
        const bool idle = now - lastChange > 1200;
        const int stableInterval = sawPageFlip ? (idle ? 50 : 24) : (idle ? 12 : 4);
        const int interval = busy               ? 16
                             : now < inputUntil ? 2
                             : gpu.active()     ? (idle ? 12 : 5)
                             : verifyRows > 0   ? 1
                                                : stableInterval;
        if (!flipped && now - lastScan < interval) {
            usleep(busy ? 5000 : now - lastChange > 1200 ? 2000 : 650);
            continue;
        }
        lastScan = now;
        auto it =
            std::find_if(cache.begin(), cache.end(), [id](const Mapping &m) { return m.id == id; });
        Mapping &m = it == cache.end() ? cache[slot++ % cache.size()] : *it;
        if (m.id != id)
            m.load(fd, id, sw, sh);
        m.sync(DMA_BUF_SYNC_START);
        // A flip can contain a thin glyph or caret entirely between coarse samples.
        if (flipped) {
            sawPageFlip |= lastFb != 0;
            lastChange = now;
            lastFb = id;
        }
        const bool onlyVerify = !flipped && !busy && !full && (verifyNext || verifyRows > 0);
        Rect r = onlyVerify ? Rect{w, h, 0, 0} : desk.coarse(m);
        const bool wideChange = r.area() > w * h / 3;
        if (!busy && gpu.active() && !wideChange) {
            Rect fine{w, h, 0, 0};
            const bool submit = now - lastGpu >= (now < inputUntil ? 9 : idle ? 30 : 18);
            if (!gpu.scan(m, submit, fine))
                full = true;
            if (submit)
                lastGpu = now;
            if (!fine.empty())
                r.include(fine.x0, fine.y0, fine.x1, fine.y1);
        }
        if (!gpu.active() && flipped && !full && !busy && !verifyNext && r.empty() &&
            now - lastSweep >= 80) {
            // A flip with no coarse hit often contains text or a blinking caret. Check
            // the whole output in short slices while remaining responsive to the next flip.
            verifyRows = h + 80;
            lastSweep = now;
        }
        verifyNext = false;
        if (!r.empty())
            lastChange = now;
        if (!full && wideChange) {
            lastBusy = now;
            if (!busy)
                desk.signal(2);
            busy = true;
        }
        if (busy && now - lastBusy >= 400) {
            busy = false;
            full = true;
            // Reinitialize both the comparison reference and the displayed keyframe together.
            if (gpu.active()) {
                m.sync(DMA_BUF_SYNC_END);
                continue;
            }
        }
        if (!busy) {
            if (full)
                r = {0, 0, w, h};
            else if (!gpu.active() && r.empty()) {
                const int rows = verifyRows > 0 ? 80 : 16;
                r = desk.exactBand(m, rows);
                verifyRows = std::max(0, verifyRows - rows);
                lastVerify = now;
            } else if (!gpu.active() && now - lastVerify >= 16) {
                // Publish the coarse hit first, then reserve the next pass for other rows.
                verifyNext = true;
            }
            if (!r.empty())
                desk.copy(m, r);
        }
        m.sync(DMA_BUF_SYNC_END);
        if (!busy && !r.empty()) {
            desk.publish(r);
            full = false;
        }
        if (now - heartbeat >= 700) {
            desk.signal(4);
            heartbeat = now;
        }
        // After an idle period reduce polling; full verification continues.
        usleep(busy ? 7000 : 650);
    }
}

int main(int argc, char **argv) {
    if (argc != 7)
        return 1;
    int sw = atoi(argv[3]), sh = atoi(argv[4]), w = atoi(argv[5]), h = atoi(argv[6]);
    if (w < 128 || h < 72 || w > sw || h > sh || int64_t(w) * h > 1920 * 1200 || sw > 16384 ||
        sh > 16384)
        return 1;
    // Vendor graphics libraries may print startup information to stdout.
    streamFd = dup(STDOUT_FILENO);
    if (streamFd < 0 || dup2(STDERR_FILENO, STDOUT_FILENO) < 0)
        return 1;
    try {
        run(argv[1], strtoul(argv[2], nullptr, 10), sw, sh, w, h);
    } catch (const std::exception &e) {
        fprintf(stderr, "KMS updates: %s\n", e.what());
        return 1;
    }
}
