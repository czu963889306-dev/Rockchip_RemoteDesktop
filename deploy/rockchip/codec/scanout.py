import os
import socket
import subprocess
import sys
from pathlib import Path

BASE = Path(__file__).resolve().parent


def parse_request(line):
    fields = line.split()
    version = fields.pop(0) if fields and fields[0] in (b'FLV1', b'FLV2', b'UPD1') else None
    if len(fields) != (6 if version in (b'FLV2', b'UPD1') else 4) or not all(f.isdigit() for f in fields):
        raise ValueError('invalid capture request')
    numbers = list(map(int, fields))
    source = tuple(numbers[:2]) if version in (b'FLV2', b'UPD1') else None
    width, height, fps, bitrate = numbers[-4:]
    if not (128 <= width <= 4096 and 72 <= height <= 4096 and width % 2 == height % 2 == 0
            and 1 <= fps <= 60 and 100_000 <= bitrate <= 100_000_000):
        raise ValueError('unsupported stream dimensions, frame rate or bitrate')
    return source, width, height, fps, bitrate, version


def capture_command(source, width, height, fps, bitrate, version):
    compatibles = Path('/proc/device-tree/compatible').read_bytes().split(b'\0')
    if not any(c.startswith(b'rockchip,') for c in compatibles):
        raise ValueError('Rockchip capture is unavailable on this platform')
    probe = subprocess.run([BASE/'kms-source'], check=True, capture_output=True, timeout=2, text=True)
    card, plane, sw, sh, fourcc, linear = probe.stdout.split()
    size = int(sw), int(sh)
    if source is not None and source != size:
        raise ValueError(f'KMS surface {size} differs from selected desktop {source}')
    if version == b'UPD1':
        if linear != '1' or int(fourcc, 16).to_bytes(4, 'little') not in (b'XR24', b'AR24', b'XB24', b'AB24'):
            raise ValueError('desktop updates require linear 32-bit RGB')
        return [str(BASE/'kms-updates'), card, plane, sw, sh, str(width), str(height)]
    if any(p.name == 'rga' or p.name[3:].isdigit() for p in Path('/dev').glob('rga*')):
        vf = f'scale_rkrga=w={width}:h={height}:format=nv12:async_depth=0'
    else:
        # Linear framebuffers can be downloaded on BSPs without an RGA device.
        formats = {b'XR24':'bgr0', b'AR24':'bgra', b'XB24':'rgb0', b'AB24':'rgba',
                   b'RG16':'rgb565le', b'NV12':'nv12'}
        native = formats.get(int(fourcc, 16).to_bytes(4, 'little'))
        if not native or linear != '1':
            raise ValueError('scanout requires an RGA-compatible driver for this pixel format')
        vf = f'hwdownload,format={native},scale={width}:{height}:flags=fast_bilinear,format=nv12'
    print(f'KMS {card} plane={plane} {sw}x{sh} -> {width}x{height}@{fps} {vf.split(",")[0]}',
          file=sys.stderr, flush=True)
    output = (['-flvflags','no_metadata+no_duration_filesize','-f','flv']
              if version else ['-bsf:v','h264_metadata=aud=insert','-f','h264'])
    return [str(BASE/'ffmpeg'), '-nostdin','-hide_banner','-loglevel','warning',
            '-init_hw_device','rkmpp=rk','-filter_hw_device','rk',
            '-fflags','+nobuffer','-fpsprobesize','4','-f','kmsgrab','-device',card,
            '-plane_id',plane,'-framerate',str(fps),'-i','-','-vf',vf,
            '-c:v','h264_rkmpp','-flags:v','+low_delay','-profile:v','baseline',
            '-rc_mode','VBR','-b:v',str(bitrate * 2 // 3),'-qp_min_i','20','-qp_min','20',
            '-maxrate',str(bitrate),'-bf','0','-g',str(max(1,fps//2)),
            '-fps_mode','passthrough','-enc_time_base','1:90000','-flush_packets','1',
            *output,'pipe:1']


def main():
    peer = socket.socket(fileno=0)
    peer.settimeout(3)
    with peer.makefile('rb') as reader:
        line = reader.readline(80)
    if not line.endswith(b'\n'):
        raise ValueError('incomplete capture request')
    cmd = capture_command(*parse_request(line))
    peer.setblocking(True)
    env = {'LD_LIBRARY_PATH': str(BASE/'lib'), 'PATH': '/usr/bin:/bin'}
    plugin = BASE/'kms-damage-opencl.so'
    if Path(cmd[0]).name == 'kms-updates' and plugin.is_file():
        env['QTRD_RK_DAMAGE_LIBRARY'] = str(plugin)
        env['LD_LIBRARY_PATH'] = str(BASE/'opencl') + ':' + env['LD_LIBRARY_PATH']
    os.execve(cmd[0], cmd, env)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        sys.exit(f'KMS capture unavailable: {error}')
