import os
import socket
import sys
from pathlib import Path

# One request on a mode-0660 Unix socket. Only fixed capture and encoder options
# reach FFmpeg. Losing the viewer closes stdout and the capture process exits.
def main():
    peer = socket.socket(fileno=0)
    peer.settimeout(3)
    with peer.makefile('rb') as reader:
        request = reader.readline(80).split()
    framed = request[:1] == [b'FLV1']
    if framed:
        request = request[1:]
    if len(request) != 4 or any(not field.isdigit() for field in request):
        return 1
    width, height, fps, bitrate = map(int, request)
    if not (128 <= width <= 3840 and 72 <= height <= 2160 and width % 2 == height % 2 == 0
            and 1 <= fps <= 60 and 100_000 <= bitrate <= 100_000_000):
        return 1
    peer.setblocking(True)
    base = Path(__file__).resolve().parent
    exe = str(base/'ffmpeg')
    # FLV tags carry one complete H.264 access unit and its capture timestamp.
    # Four-number requests are retained for existing raw Annex B consumers.
    output = (['-flvflags', 'no_metadata+no_duration_filesize', '-f', 'flv']
              if framed else ['-bsf:v', 'h264_metadata=aud=insert', '-f', 'h264'])
    os.execve(exe, [exe, '-nostdin', '-hide_banner', '-loglevel', 'warning',
        '-init_hw_device','rkmpp=rk','-filter_hw_device','rk',
        # Detect the real capture cadence, then start at the current scanout.
        '-fflags','+nobuffer','-fpsprobesize','4','-f','kmsgrab','-device','/dev/dri/card0','-framerate',str(fps),'-i','-',
        '-vf',f'scale_rkrga=w={width}:h={height}:format=nv12:async_depth=0',
        '-c:v','h264_rkmpp','-flags:v','+low_delay','-profile:v','baseline','-rc_mode','VBR','-b:v',str(bitrate * 2 // 3),
        # A static screen otherwise drives MPP toward QP 0 and produces very
        # large IDR bursts, even when the average bitrate stays under budget.
        '-qp_min_i','20','-qp_min','20','-maxrate',str(bitrate),'-bf','0',
        '-g',str(max(1,fps//2)), '-fps_mode','passthrough','-enc_time_base','1:90000',
        '-flush_packets','1', *output, 'pipe:1'],
        {'LD_LIBRARY_PATH': str(base/'lib'), 'PATH':'/usr/bin:/bin'})
if __name__ == '__main__':
    sys.exit(main())
