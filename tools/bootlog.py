import os, sys, time, termios, fcntl, struct, select

PORT = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyUSB0"
SECONDS = float(sys.argv[2]) if len(sys.argv) > 2 else 6

fd = os.open(PORT, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
attrs = termios.tcgetattr(fd)
attrs[0] = 0                      # iflag
attrs[1] = 0                      # oflag
attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
attrs[3] = 0                      # lflag
attrs[4] = attrs[5] = termios.B115200
termios.tcsetattr(fd, termios.TCSANOW, attrs)

TIOCMGET, TIOCMSET = 0x5415, 0x5418
DTR, RTS = 0x002, 0x004

def set_lines(dtr, rts):
    v = struct.unpack("I", fcntl.ioctl(fd, TIOCMGET, struct.pack("I", 0)))[0]
    v = (v | DTR) if dtr else (v & ~DTR)
    v = (v | RTS) if rts else (v & ~RTS)
    fcntl.ioctl(fd, TIOCMSET, struct.pack("I", v))

# Normal reset (run firmware, not bootloader): DTR off (GPIO0 high), pulse RTS (EN low)
set_lines(False, True)
time.sleep(0.15)
set_lines(False, False)
termios.tcflush(fd, termios.TCIFLUSH)

buf = b""
end = time.time() + SECONDS
while time.time() < end:
    r, _, _ = select.select([fd], [], [], 0.2)
    if r:
        try:
            buf += os.read(fd, 4096)
        except BlockingIOError:
            pass
os.close(fd)
sys.stdout.write(buf.decode("utf-8", "replace"))
