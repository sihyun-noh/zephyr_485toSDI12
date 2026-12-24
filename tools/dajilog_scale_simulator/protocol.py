import re
import struct

STATES = (
    "IDLE",
    "ZERO_WAIT_STABLE",
    "ZERO_CAPTURED",
    "SPAN_WAIT_STABLE",
    "REVIEW_READY",
    "SAVE_PENDING",
    "FAILED",
)
DIVISIONS = (1, 2, 5, 10, 20, 50, 100)


def packet(op, seq, value=0, flags=0):
    return struct.pack("<BBBBi", 1, op, seq, flags, value)


def decode(identifier, data):
    if len(data) != 8 or data[0] != 1:
        return None
    _, op, seq, flags, value = struct.unpack("<BBBBi", data)
    if identifier == 0x322 and op == 0x81:
        return dict(net_mg=value, stable=seq, tare=flags)
    if identifier != 0x321:
        return None
    if op == 0x83:
        active, pending = struct.unpack_from("<HH", data, 4)
        return dict(active=flags & 1, e_g=active, pending_e_g=pending)
    if op in (0x80, 0x82):
        return dict(cal=STATES[flags] if flags < len(STATES) else "?", cmd_err=value)


def parse_usb(line):
    return dict(
        re.findall(
            r"\b(raw|stable|net_mg|cal|adc_err|cmd_err|e_g|active|pending_e_g)=([A-Za-z0-9_-]+)",
            line,
        )
    )


class Demo:
    """In-memory test fixture. Load is expressed in mg."""

    state = load = tare = zero = reference = pending = 0
    division = 10
    factor = 1.0

    def sample(self):
        step = self.division * 1000
        net = round(((self.load - self.zero) * self.factor - self.tare) / step) * step
        return packet(0x81, 1, max(-(2**31), min(2**31 - 1, net)), int(bool(self.tare)))

    def reply(self, data):
        _, op, seq, _, value = struct.unpack("<BBBBi", data)
        error = 0
        if op == 2:
            return struct.pack(
                "<BBBBHH",
                1,
                0x83,
                seq,
                1 | (2 if self.state else 0),
                self.division,
                self.pending,
            )
        if op == 1:
            return packet(0x80, seq, 0, self.state)
        if op == 16 and self.state == 0:
            self.state = 1
        elif op == 18 and self.state == 1:
            self.origin = self.load
            self.state = 2
        elif op == 17 and self.state == 2 and value > 0:
            self.reference = value
            self.state = 3
        elif op == 19 and self.state == 3 and self.load > self.origin:
            self.span = self.load - self.origin
            self.state = 4
        elif op == 22 and self.state == 4 and value in DIVISIONS:
            self.pending = value
        elif op == 20 and self.state == 4 and self.pending:
            self.zero, self.factor = self.origin, self.reference / self.span
            self.division = self.pending
            self.state = self.pending = self.tare = 0
        elif op == 21:
            self.state = self.pending = 0
        elif op == 32:
            self.tare = (self.load - self.zero) * self.factor
        elif op == 33:
            self.tare = 0
        else:
            error = -22
        return packet(0x82, seq, error, self.state)
