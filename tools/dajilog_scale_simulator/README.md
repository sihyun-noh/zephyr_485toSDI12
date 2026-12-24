# Dajilog Scale Simulator

Python 3.12 권장. 저장소 루트에서 `bash tools/dajilog_scale_simulator/run.sh` 실행.
처음 실행하면 전용 가상환경에 PySide6와 pyserial을 설치합니다.
Waveshare 드라이버는 같은 저장소의 tools/ejection_can_simulator/src에서 가져옵니다.

- 모의 저울은 메모리에서만 동작합니다. 모의 하중은 g 단위이며 항상 안정 상태입니다. RAW는 예시 값입니다.
- 실제 보드에서는 USB CDC와 Waveshare USB-CAN-A 포트를 각각 선택하고 연결합니다. 단독 연결도 가능합니다. 같은 포트를 사용하는 screen은 먼저 종료하세요.
- USB CDC에서는 scale status와 device info를 요청하고 주기 로그를 읽습니다. CAN은 표준 500 kbit/s이며 0x322 측정값과 0x321 응답을 표시합니다. 두 화면은 각 경로의 최근 값이므로 동시 샘플은 아닙니다.
- 0x320은 고정 ID입니다. 보정 시 버스에는 대상 저울 한 대와 이 제어기만 연결하세요. 다른 제어기의 명령과 응답이 섞일 수 있습니다.
- 무부하에서 보정 시작 후 stable=1에서 영점을 캡처합니다. 기준추 질량을 g 단위로 설정하고 하중을 올린 뒤 stable=1에서 스팬을 캡처합니다. 눈금을 설정하고 저장합니다. 모의 모드에서는 하중 입력란을 바꾸세요.
- 각 단계에서 cmd_err=0과 cal 상태를 확인하세요. 저장 후 설정 조회로 active=1 및 e_g를 확인하세요. 응답 시간 초과 시 자동 재전송하지 않습니다.
- macOS/Linux 테스트는 이 폴더에서 `.venv/bin/python test_app.py`로 실행합니다.
