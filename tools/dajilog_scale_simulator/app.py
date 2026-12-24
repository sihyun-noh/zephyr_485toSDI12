import sys
from functools import partial
from pathlib import Path
from time import monotonic, strftime

import serial
from serial.tools import list_ports
from PySide6.QtCore import QTimer
from PySide6.QtWidgets import (
    QApplication,
    QWidget,
    QVBoxLayout,
    QHBoxLayout,
    QLabel,
    QPushButton,
    QComboBox,
    QGroupBox,
    QPlainTextEdit,
    QSpinBox,
    QMessageBox,
)
from protocol import Demo, DIVISIONS, decode, packet, parse_usb

sys.path.insert(
    0, str(Path(__file__).resolve().parents[1] / "ejection_can_simulator/src")
)
from ejection_can_simulator.can_adapter import (
    CanFrame,
    FrameParser,
    encode_config,
    encode_frame,
    SERIAL_BAUDRATE,
)


def row(parent, *widgets):
    layout = QHBoxLayout()
    parent.addLayout(layout)
    for widget in widgets:
        layout.addWidget(widget)


def button(title, fn):
    obj = QPushButton(title)
    obj.clicked.connect(lambda: fn())
    return obj


def grams(initial):
    obj = QSpinBox()
    obj.setRange(0, 1000000)
    obj.setValue(initial)
    obj.setSuffix(" g")
    return obj


class Window(QWidget):
    def __init__(self):
        super().__init__()
        self.setWindowTitle("Dajilog Scale • USB CDC + CAN")
        self.resize(860, 620)
        self.ports, self.select, self.buttons = {}, {}, {}
        self.labels, self.values, self.last = {}, {}, {}
        self.seq, self.pending, self.next_sample = 0, None, 0
        self.demo = Demo()
        root = QVBoxLayout(self)
        self.mode = QComboBox()
        self.mode.addItems(["모의 저울", "실제 보드"])
        self.load = grams(0)
        self.load.setMaximum(30000)
        row(
            root,
            self.mode,
            QLabel("모의 하중"),
            self.load,
            button("포트 검색", self.refresh),
        )
        panels = []
        for key, title in (("USB", "USB CDC"), ("CAN", "CAN  •  500 kbit/s")):
            box = QGroupBox(title)
            panels.append(box)
            col = QVBoxLayout(box)
            self.select[key] = QComboBox()
            self.buttons[key] = button("연결", partial(self.toggle, key))
            row(col, self.select[key], self.buttons[key])
            weight, detail = QLabel(), QLabel()
            weight.setStyleSheet("font-size: 32px; font-weight: bold; color: #159981")
            detail.setWordWrap(True)
            detail.setMinimumHeight(65)
            self.labels[key] = weight, detail
            col.addWidget(weight)
            col.addWidget(detail)
            self.reset(key)
        row(root, *panels)
        self.reference = grams(10000)
        self.reference.setMinimum(1)
        self.div = QComboBox()
        self.div.addItems([str(x) for x in DIVISIONS])
        self.div.setCurrentText("10")
        self.controls = QGroupBox("CAN 제어   •   0x320 → 0x321")
        root.addWidget(self.controls)
        col = QVBoxLayout(self.controls)

        def cmd(name, op):
            return button(name, partial(self.send, op))

        row(
            col,
            cmd("상태", 1),
            cmd("설정", 2),
            cmd("Tare", 32),
            cmd("Tare 해제", 33),
            cmd("보정 취소", 21),
        )
        row(
            col,
            cmd("1  보정 시작", 16),
            cmd("2  영점 캡처", 18),
            self.reference,
            cmd("3  기준추 설정", 17),
        )
        row(
            col,
            cmd("4  스팬 캡처", 19),
            QLabel("눈금 (g)"),
            self.div,
            cmd("5  눈금 설정", 22),
            cmd("6  저장", 20),
        )
        self.result = QLabel()
        root.addWidget(self.result)
        self.log = QPlainTextEdit()
        self.log.setReadOnly(True)
        self.log.setMaximumBlockCount(600)
        row(
            root,
            button("USB scale status", partial(self.query, "scale status")),
            button("USB device info", partial(self.query, "device info")),
            button("기록 지우기", self.log.clear),
        )
        root.addWidget(self.log)
        self.refresh()
        self.mode.currentIndexChanged.connect(self.switch)
        self.switch()
        self.timer = QTimer(self)
        self.timer.timeout.connect(self.tick)
        self.timer.start(30)

    def note(self, msg):
        self.log.appendPlainText(strftime("%H:%M:%S ") + msg)

    def reset(self, key):
        self.values[key] = {}
        self.last[key] = 0
        self.labels[key][0].setText("— kg")
        self.labels[key][1].setText("수신 대기")

    def refresh(self):
        paths = [p.device for p in list_ports.comports()]
        for key, box in self.select.items():
            if key not in self.ports:
                previous = box.currentText()
                box.clear()
                box.addItems(paths)
                box.setCurrentText(previous)

    def switch(self):
        self.demo = Demo() if self.mode.currentIndex() == 0 else None
        self.load.setEnabled(bool(self.demo))
        for key in self.select:
            self.disconnect_port(key)
        self.log.clear()
        self.result.setText(
            "모의 모드 • 실제 장치에 전송하지 않습니다"
            if self.demo
            else "실제 보드 • CAN 버스에 저울 한 대만 연결하세요."
        )

    def disconnect_port(self, key):
        if key in self.ports:
            self.ports.pop(key).close()
        self.reset(key)
        self.buttons[key].setText("연결")
        self.buttons[key].setEnabled(not self.demo)
        self.select[key].setEnabled(not self.demo)
        if key == "CAN":
            self.pending = None
            self.controls.setEnabled(bool(self.demo))

    def toggle(self, key):
        if key in self.ports:
            self.disconnect_port(key)
            return
        path = self.select[key].currentText()
        if not path or any(p.port == path for p in self.ports.values()):
            self.note("사용 가능한 다른 포트를 선택하세요.")
            return
        try:
            port = serial.Serial(
                path,
                115200 if key == "USB" else SERIAL_BAUDRATE,
                timeout=0,
                write_timeout=0.3,
            )
            self.ports[key] = port
            if key == "CAN":
                self.parser = FrameParser()
                port.write(encode_config(500000))
                self.controls.setEnabled(True)
            else:
                self.buffer = b""
            self.buttons[key].setText("해제")
            self.select[key].setEnabled(False)
            self.note(f"{key} 연결 {path}")
        except (OSError, ValueError) as exc:
            self.disconnect_port(key)
            self.note(str(exc))

    def query(self, command):
        if self.demo:
            self.note(
                "모의 USB • scale status"
                if command == "scale status"
                else "모의 USB • Dajilog Scale DEMO"
            )
        elif "USB" in self.ports:
            try:
                self.ports["USB"].write(("\r\n" + command + "\r\n").encode())
            except OSError as exc:
                self.disconnect_port("USB")
                self.note(str(exc))
        else:
            self.note("USB CDC 연결 필요")

    def send(self, op):
        if op == 20 and not self.demo:
            if (
                QMessageBox.question(
                    self, "EEPROM 저장", "연결된 저울의 보정값을 덮어쓸까요?"
                )
                != QMessageBox.Yes
            ):
                return
        value = {
            17: self.reference.value() * 1000,
            22: int(self.div.currentText()),
        }.get(op, 0)
        self.seq = (self.seq + 1) % 256
        data = packet(op, self.seq, value)
        self.pending = (self.seq, {1: 128, 2: 131}.get(op, 130), monotonic() + 2)
        self.controls.setEnabled(False)
        self.result.setText(f"0x{op:02X} 응답 대기")
        self.note("TX 320 " + data.hex(" "))
        if self.demo:
            self.demo.load = self.load.value() * 1000
            self.receive(0x321, self.demo.reply(data))
        elif "CAN" in self.ports:
            try:
                self.ports["CAN"].write(encode_frame(CanFrame(0x320, data)))
            except OSError as exc:
                self.disconnect_port("CAN")
                self.result.setText(str(exc))

    def update_panel(self, key, fields):
        self.values[key].update(fields)
        weight, detail = self.labels[key]
        if "net_mg" in fields:
            self.last[key] = monotonic()
            weight.setText(f"{int(fields['net_mg']) / 1e6:,.6f} kg")
        detail.setText(
            "   ".join(f"{k}={v}" for k, v in self.values[key].items() if k != "net_mg")
        )

    def receive(self, identifier, data):
        fields = decode(identifier, data)
        if not fields:
            return
        self.note(f"RX {identifier:03X} " + data.hex(" "))
        if identifier == 0x321:
            if not self.pending or self.pending[:2] != (data[2], data[1]):
                return
            self.pending = None
            self.controls.setEnabled(True)
            self.result.setText(f"응답 #{data[2]}   " + str(fields))
        self.update_panel("CAN", fields)

    def tick(self):
        now = monotonic()
        if self.demo and now >= self.next_sample:
            self.next_sample = now + 0.2
            self.demo.load = self.load.value() * 1000
            data = self.demo.sample()
            self.receive(0x322, data)
            self.update_panel(
                "USB",
                parse_usb(
                    f"raw={self.load.value() * 100} stable=1 "
                    f"net_mg={decode(0x322, data)['net_mg']} cal={self.demo.state}"
                ),
            )
        for key, port in list(self.ports.items()):
            try:
                chunk = port.read(min(8192, port.in_waiting))
                if key == "CAN":
                    for frame in self.parser.feed(chunk):
                        if not frame.is_extended:
                            self.receive(frame.arbitration_id, frame.data)
                else:
                    *lines, self.buffer = (self.buffer + chunk).split(b"\n")
                    self.buffer = self.buffer[-4096:]
                    for raw in lines:
                        line = raw.decode(errors="replace").strip()
                        if line:
                            self.note("USB " + line)
                            self.update_panel(key, parse_usb(line))
            except (OSError, ValueError) as exc:
                self.disconnect_port(key)
                self.note(str(exc))
        if self.pending and now > self.pending[2]:
            self.pending = None
            self.controls.setEnabled(True)
            self.result.setText("응답 시간 초과 • 상태와 설정을 다시 조회하세요.")
        for key, stamp in self.last.items():
            if stamp and now - stamp > 3:
                self.labels[key][0].setText("수신 지연")
                self.last[key] = 0

    def closeEvent(self, event):
        for key in list(self.ports):
            self.disconnect_port(key)
        event.accept()


if __name__ == "__main__":
    app = QApplication(sys.argv)
    window = Window()
    window.show()
    sys.exit(app.exec())
