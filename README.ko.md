# RCTailRemote

[English](README.md) · [내려받기](https://github.com/rcazussie-arch/RCTailRemote/releases/latest) · [변경 기록(영어)](CHANGELOG.md)

내 Tailscale 네트워크 안에서 **Mac**과 **Windows(x64)** 를 원격으로 조작하는 프로그램입니다. 조작할 컴퓨터에 설치하고 비밀번호를 정하면, 다른 Mac이나 PC의 앱에서, 또는 어떤 기기의 브라우저에서든 접속할 수 있습니다.

**원작은 Lewis Orton과 기여자들의 [TailRemote](https://github.com/LewisOrton/tailremote)입니다.** RCTailRemote는 이를 고친 [CokacRemote](https://github.com/kstost/cokactail)를 바탕으로 따로 만든 버전이며, 원래의 AGPL-3.0 라이선스와 저작권 표시, 커밋 이력을 그대로 유지합니다. 자세한 내용은 [NOTICE.md](NOTICE.md)에 있습니다.

## 주요 기능

- **비밀번호 필수**: 비밀번호를 정하기 전에는 원격 접속을 받지 않습니다.
- **Tailscale 전용**: 영상과 입력이 내 Tailscale 네트워크로만 오갑니다.
- **전용 창**: 앱에서 컴퓨터를 고르면 브라우저 대신 앱의 창으로 열립니다.
- **시스템 단축키 전달**: `⌘Tab`, `⌘Space`, `Alt+Tab`, `Windows` 키 등이 원격 컴퓨터로 갑니다.
- **클립보드 자동 공유**: 복사한 글이 붙여넣기 키를 누르지 않아도 양쪽으로 넘어갑니다.
- **접속 기록**: `rctailremote log`로 로그인과 접속 시각을 볼 수 있습니다.
- **서버 스위치(Windows)**: 접속을 받는 서버를 끄고 켤 수 있고, 재부팅해도 유지됩니다.

## 설치

두 기기를 같은 [Tailscale](https://tailscale.com) 네트워크에 연결한 뒤 [최신 릴리스](https://github.com/rcazussie-arch/RCTailRemote/releases/latest)에서 파일을 받으세요.

> 1.4.13 이하(CokacRemote)를 쓰고 있었다면 먼저 삭제하세요. 같은 포트를 써서 함께 실행할 수 없고, 설정은 옮겨지지 않습니다.

**Mac** (Apple Silicon, macOS 13 이상)

1. ZIP을 풀고 `RCTailRemote`를 응용 프로그램 폴더로 옮겨 엽니다.
2. Apple 공증을 받지 않은 앱이라 처음에는 막힙니다. 시스템 설정 → 개인정보 보호 및 보안에서 **그래도 열기**를 누르세요.
3. 원격 비밀번호를 정합니다. 이 Mac을 조작하려면 화면 기록과 손쉬운 사용 권한이 필요하고, 이 Mac에서 접속할 때 시스템 단축키를 보내려면 손쉬운 사용 권한이 필요합니다.

**Windows** (10/11 x64)

1. `setup.exe`를 실행합니다. 자체 서명 파일이라 알 수 없는 게시자 경고가 나올 수 있습니다.
2. 이 PC를 조작하게 하려면 원격 비밀번호를 정합니다.

## 접속

- **앱에서**: Mac은 **내 기기**, Windows는 **리모트 · 다른 컴퓨터 제어**에서 컴퓨터를 고르고 그 컴퓨터의 원격 비밀번호를 입력합니다.
- **브라우저에서**: 조작할 컴퓨터에 표시된 `https://…ts.net:7443` 주소를 열고 비밀번호를 입력합니다. 휴대폰과 태블릿도 됩니다.

방향별 방법은 [연결 안내](macos/Packaging/Connection-Guide.txt)에 있습니다.

## 전용 창

| | Mac | Windows |
| --- | --- | --- |
| 원격으로 가는 키 | `⌘Tab`, `⌘Space`, `⌘Q`, `⌃`방향키, 화면 캡처, F1~F12 | `Windows` 키, `Alt+Tab`, `Alt+F4`, `Ctrl+Esc`, `Print Screen` |
| 키보드 돌려받기 | `⌃⌥⇧⌘Esc` 또는 다른 창 클릭 | `Ctrl+Alt+Shift+Win+Esc` 또는 다른 창 클릭 |
| 끄고 켜기 | 위쪽 메뉴의 **원격 화면** | 창 제목 줄 오른쪽 클릭 |

- 접속하면 이 컴퓨터에 복사돼 있던 글이 원격 컴퓨터의 클립보드를 덮어씁니다. 비밀번호 관리자가 비공개로 표시한 글은 보내지 않지만, 직접 복사한 비밀번호는 구분하지 못합니다.
- 이미지는 붙여넣기 키를 눌러야 넘어갑니다.
- Mac 전용 창에서는 원격 컴퓨터가 보낸 파일을 아직 내려받을 수 없습니다. **원격 화면 → 브라우저로 열기**를 쓰세요.

## 알아둘 점

- 자동 업데이트가 없습니다. 새 버전은 릴리스 페이지에서 받으세요.
- Mac을 재시동한 뒤에는 누군가 그 Mac에서 로그인해야 접속할 수 있습니다. 잠긴 Mac에는 접속해서 잠금을 풀 수 있습니다.
- 같은 Wi-Fi인데 화면이 끊기듯 늦으면 Mac의 AirDrop을 꺼 보세요. AirDrop이 켜져 있을 때 Wi-Fi 지연이 크게 튀는 것을 확인한 적이 있습니다.
- 보증 없이 제공합니다. 보안 범위와 한계는 [SECURITY.md](SECURITY.md)를 보세요.

## 라이선스

[AGPL-3.0](LICENSE). 외부 구성 요소의 고지는 [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md)에 있습니다. 직접 빌드하는 방법은 [README.md](README.md#build)와 [개발 문서](docs/DEVELOPMENT.md)를 보세요.
