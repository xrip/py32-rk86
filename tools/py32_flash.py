# Flash, byte-verify, and run a binary on PY32F003 via UART ROM bootloader.
import sys, struct, time, serial

if len(sys.argv) < 3:
    print("Usage: python tools/py32_flash.py <PORT> <firmware.bin> [--reboot]")
    sys.exit(1)

PORT = sys.argv[1]
BIN_PATH = sys.argv[2]
DO_REBOOT = "--reboot" in sys.argv[3:]
BASE_ADDR = 0x08000000
BLOCK = 128
ACK = 0x79
NACK = 0x1F
BUSY = 0xAA

data = open(BIN_PATH, "rb").read()
if len(data) % 4:
    data += b"\xFF" * (4 - (len(data) % 4))
print(f"Flashing {BIN_PATH} ({len(data)} bytes) to {PORT}...")

if DO_REBOOT:
    print("Sending ~B at 115200 8N1 to reboot firmware into ROM bootloader...")
    with serial.Serial(PORT, 115200, bytesize=8, parity=serial.PARITY_NONE, stopbits=1, timeout=0.2) as s0:
        time.sleep(0.05)
        s0.reset_input_buffer()
        s0.write(b"~")
        s0.flush()
        time.sleep(0.25)
        s0.read(s0.in_waiting or 256)
        s0.write(b"B")
        s0.flush()
        time.sleep(0.15)
        resp = s0.read(s0.in_waiting or 256)
        print("Reboot ack:", repr(resp.decode("utf-8", errors="replace")[-60:]))
    time.sleep(0.25)

def wait_ack(ser, ctx, timeout=1.5):
    deadline = time.time() + timeout
    while time.time() < deadline:
        b = ser.read(1)
        if not b:
            continue
        if b[0] == BUSY:
            continue
        if b[0] == ACK:
            return
        raise RuntimeError(f"{ctx}: expected ACK (0x79), got 0x{b[0]:02X}")
    raise RuntimeError(f"{ctx}: timeout waiting for ACK")

def send_cmd(ser, cmd, ctx, timeout=1.5):
    ser.write(bytes([cmd, (~cmd) & 0xFF]))
    ser.flush()
    wait_ack(ser, ctx, timeout=timeout)

def send_addr(ser, addr, ctx):
    a = struct.pack(">I", addr)
    chk = a[0] ^ a[1] ^ a[2] ^ a[3]
    ser.write(a + bytes([chk]))
    ser.flush()
    wait_ack(ser, ctx)

with serial.Serial(PORT, 115200, bytesize=8, parity=serial.PARITY_EVEN, stopbits=1, timeout=0.25) as ser:
    time.sleep(0.05)
    ser.reset_input_buffer()

    # Always send 0x7F first so fresh ROM bootloader auto-bauds accurately.
    ser.write(b"\x7F")
    ser.flush()
    time.sleep(0.05)
    r = ser.read(ser.in_waiting or 8)
    if not r:
        # Already synced: 0x7F was byte 1 of a 2-byte cmd; finish it with 0xFF.
        ser.write(b"\xFF")
        ser.flush()
        time.sleep(0.05)
        ser.read(ser.in_waiting or 8)
    elif r[0] not in (ACK, NACK):
        raise RuntimeError(f"SYNC 0x7F failed: got {r.hex()}")

    ser.write(b"\x02\xFD")
    ser.flush()
    time.sleep(0.05)
    r = ser.read(ser.in_waiting or 8)
    if r == b"\x1F":
        ser.write(b"\xFF")
        ser.flush()
        time.sleep(0.05)
        ser.read(ser.in_waiting or 8)
        ser.write(b"\x02\xFD")
        ser.flush()
        time.sleep(0.05)
        r = ser.read(ser.in_waiting or 8)
    if not (len(r) >= 5 and r[0] == ACK and r[-1] == ACK):
        raise RuntimeError(f"GET ID failed: {r.hex()}")
    pid = (r[2] << 8) | r[3]
    print(f"Connected: chip PID=0x{pid:04X}")

    print("Erasing Flash...")
    send_cmd(ser, 0x44, "EXT_ERASE")
    ser.write(b"\xFF\xFF\x00")
    ser.flush()
    wait_ack(ser, "MASS_ERASE", timeout=8.0)
    print("Erase OK")

    # Write in 128-byte pages
    t0 = time.time()
    for off in range(0, len(data), BLOCK):
        chunk = data[off : off + BLOCK]
        n = len(chunk) - 1
        chk = n
        for x in chunk:
            chk ^= x
        send_cmd(ser, 0x31, f"WRITE cmd @0x{BASE_ADDR+off:08X}")
        send_addr(ser, BASE_ADDR + off, f"WRITE addr @0x{BASE_ADDR+off:08X}")
        ser.write(bytes([n]) + chunk + bytes([chk]))
        ser.flush()
        wait_ack(ser, f"WRITE data @0x{BASE_ADDR+off:08X}", timeout=1.5)
    print(f"Write OK ({len(data)} bytes in {time.time() - t0:.2f}s)")

    # Read back and verify every single byte
    t1 = time.time()
    verified = bytearray()
    for off in range(0, len(data), BLOCK):
        sz = min(BLOCK, len(data) - off)
        send_cmd(ser, 0x11, f"READ cmd @0x{BASE_ADDR+off:08X}")
        send_addr(ser, BASE_ADDR + off, f"READ addr @0x{BASE_ADDR+off:08X}")
        send_cmd(ser, sz - 1, f"READ len @0x{BASE_ADDR+off:08X}")
        rb = bytearray()
        deadline = time.time() + 1.5
        while len(rb) < sz and time.time() < deadline:
            rb.extend(ser.read(sz - len(rb)))
        if len(rb) != sz:
            raise RuntimeError(f"READ short @0x{BASE_ADDR+off:08X}: {len(rb)}/{sz}")
        verified.extend(rb)
    if bytes(verified) != data:
        for i in range(len(data)):
            if verified[i] != data[i]:
                raise RuntimeError(f"Verify mismatch at 0x{BASE_ADDR+i:08X}: got 0x{verified[i]:02X}, expected 0x{data[i]:02X}")
    print(f"Verify OK (100% byte-for-byte match in {time.time() - t1:.2f}s)")

    # Jump straight to 0x08000000 via GO
    send_cmd(ser, 0x21, "GO cmd")
    send_addr(ser, BASE_ADDR, "GO addr")
    print(f"GO 0x08000000 ACK -> switching {PORT} to 115200 8N1 to read live chip output...")

time.sleep(0.02)
with serial.Serial(PORT, 115200, bytesize=8, parity=serial.PARITY_NONE, stopbits=1, timeout=0.2) as ser:
    t_end = time.time() + 1.2
    buf = bytearray()
    while time.time() < t_end:
        chunk = ser.read(512)
        if chunk:
            buf.extend(chunk)
    print(f"Live chip UART output ({len(buf)} bytes):")
    txt = buf.decode("utf-8", errors="replace")
    for idx, line in enumerate(txt.splitlines()[:12]):
        if line.strip():
            print(f"  L{idx:02d}: {repr(line.rstrip())}")
