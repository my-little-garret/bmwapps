# MyTube · 마이튜브

BMW iDrive 7(MGU, ID7)에서 휴대폰 테더링으로 유튜브를 보는 앱입니다. iDrive 컨트롤러와 터치로 홈, 검색, 구독, 나중에 볼 동영상, 재생목록을 탐색할 수 있습니다. 기본 표시 언어는 한국어, 기본 화질은 480p입니다. 주행 중에는 기본 설정에서 영상 표시가 꺼집니다.

## 차량에서 설치

1. 차량을 휴대폰 핫스팟에 연결합니다.
2. **MGU Store → Settings → Add source**에 `my-little-garret/mytube`를 입력하고 **main** 브랜치를 선택합니다.
3. 해당 소스에서 **MyTube / 마이튜브**를 설치합니다. 차량이 소스를 받아 앱을 빌드하고 함께 제공되는 재생 서비스를 설치합니다.
4. 스토어에 **재시작 대기**가 표시되면 iDrive 화면을 재시작한 뒤 마이튜브를 엽니다.

차량에는 **MGU Store**와 **`mgu-deploy` 0.7.0 이상**이 필요합니다. RideTube가 정상 재생되는 차량에서는 Node.js 22, Python 3.12, GPU 렌더러와 iDrive 컨트롤러 연결 도구를 재사용합니다. Node.js 22가 설치되어 있지 않고 기본 목록에서도 보이지 않으면 Store에 `JustAnotherPU/mgu-apps`를 추가하고 **Releases**를 선택해 다시 확인하세요. [공용 도구별 최소 버전과 출처](docs/store-tools.ko.md) · [MGU Store 브랜치 설치 형식](https://github.com/robertnisipeanu/mgu-store/blob/main/docs/PUBLISHING.md#3-repo-tree)

RideTube와 MyTube는 차량 미디어 자원과 영상 공유 메모리 경로를 함께 사용합니다. 두 앱의 재생 서비스는 한 번에 하나씩 사용하고, 첫 실차 확인은 주차 상태에서 진행해 주세요.

### 설치 안내가 표시될 때

홈에서 재생 서비스에 연결하지 못하면 `my-little-garret/mytube`에서 `driveview-d`를 설치하거나 업데이트하라고 안내합니다. **상태 확인**은 런타임 또는 컨트롤러에 문제가 있을 때 도구와 설치 소스를 보여 줍니다. 영상 출력에 GPU 렌더러가 필요할 때는 재생 화면에서 `mgu-render`를 안내합니다.

[재생 서비스가 연결되지 않았을 때의 한국어 화면](docs/previews/dependency-ko.png)

### 유튜브 계정 연결

첫 실행 때 화면에 표시된 QR을 휴대폰으로 스캔하거나 휴대폰 브라우저에서 `google.com/device`를 엽니다. 차량 화면의 일회용 코드를 휴대폰에서 입력하고 사용할 Google 계정을 선택합니다. 연결하면 구독, 나중에 볼 동영상, 재생목록을 이용할 수 있습니다. 코드가 만료되면 앱 메뉴의 **로그인**을 눌러 다시 발급할 수 있습니다. Google 계정 비밀번호는 휴대폰의 Google 화면에서 입력합니다.

[한국어 로그인 화면 미리보기](docs/previews/signin-ko.png)

## 화면 미리보기

0.1.2부터 기본 스킨은 AIWorks Web의 EVA 테마에서 참고한 검보라 배경, 연두색 포커스, 주황색 경고와 사선 패널을 사용합니다. 실제 앱의 그리기 코드에 데모 데이터를 넣어 1920×720 iDrive 7 화면을 렌더링했습니다.

![마이튜브 한국어 홈 화면](docs/previews/home-ko.png)

![마이튜브 한국어 재생 화면](docs/previews/player-ko.png)

이미지에는 *Big Buck Bunny*에서 추출해 크기를 조정한 프레임을 사용했습니다. © 2008 Blender Foundation / www.bigbuckbunny.org. [작품 소개](https://peach.blender.org/about/) · [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/)

## 패키지 크기

| MGU Store 항목 | 설치 ID | 압축 패키지 |
| --- | --- | ---: |
| 마이튜브 | `driveview` | 약 3.70 MB |
| 마이튜브 재생 서비스 | `driveview-d` | 약 5.71 MB |
| 합계 | | 약 9.41 MB |

위 값은 MGU Store의 패키지 생성 코드로 확인한 압축 크기입니다. 앱은 시험용 SDK로 빌드했으므로 차량 SDK에 따라 크기가 달라질 수 있습니다. 공용 도구를 처음 설치해야 하는 차량에서는 해당 도구의 다운로드가 추가됩니다. 재생 서비스의 yt-dlp는 Python 3.12용으로 사전 컴파일했으며, 중복 소스 파일을 줄여 설치 크기를 낮췄습니다.

## 테더링에서 재생이 시작되는 과정

- 영상을 누르면 스트림 조회를 바로 시작합니다. 이전 영상 정지와 시청 기록의 이어보기 위치 확인은 그동안 함께 진행됩니다.
- 재생에 쓰지 않는 HLS·DASH 매니페스트는 조회하지 않습니다.
- 영상 위치를 찾는 동안 초기 오디오를 함께 받습니다. 오디오는 재생에 필요한 길이(최소 30초)가 모이면 바로 준비됩니다.
- iDrive 포커스가 재생 가능한 타일에 0.5초 이상 머무르면 해당 영상의 스트림 주소를 미리 조회합니다. 다른 영상을 선택하면 앞선 조회를 취소합니다.
- 기본 480p는 휴대폰 핫스팟이 Wi-Fi로 인식될 때도 적용됩니다. 설정에서 360p, 720p, 자동 선택으로 바꿀 수 있습니다.
- 재생 서비스는 스트림 조회(`stream_lookup`), 오디오 준비(`audio_ready`), 영상 준비(`media_ready`), 디코더 시작과 입력 준비(`decoder_launch`, `decoder_ready`), 첫 프레임 표본(`decoder_frame_sample`)까지의 시간을 로컬 로그에 기록합니다.

| 시험 조건 (프록시로 제한) | 0.1.1 | 0.1.2 |
| --- | ---: | ---: |
| 8 Mbps, 왕복 지연 80 ms | 5.8~6.4초 | 3.8~5.6초 |
| 4 Mbps, 왕복 지연 150 ms | 8.9~9.1초 | 6.2~8.0초 |

60fps 영상은 첫 영상 구간이 커서 개선 폭이 작았습니다(8 Mbps에서 5.8초 → 5.6초). 위 값은 NAS에서 실제 YouTube 영상 2개로 측정한 재생 서비스의 준비 시간(스트림 조회부터 초기 오디오와 영상 6초 확보까지)입니다. 0.1.2에서는 시청 기록 확인(로그인 시 최대 2.5초)이 이 시간과 겹쳐 진행됩니다. 차량 CPU, 오디오 연결과 디코더 시작 시간은 포함되지 않았으며, 실차 측정은 아직 하지 않았습니다.

## 디코더와 소스

영상 스트림은 프레임으로 풀어야 합니다. 약 104 KB의 C++ 실행 파일이 차량 펌웨어의 Intel Media SDK와 VA-API를 호출하며, `mgu-render`가 프레임을 표시합니다. 소리와 영상의 시간 기준은 BMW 미디어 플레이어가 제공합니다. 별도 범용 코덱팩은 필요하지 않습니다.

이 앱은 [JustAnotherPU/RideTube](https://github.com/JustAnotherPU/ridetube)를 기반으로 만든 비공식 프로젝트입니다. 앱 화면은 JavaScript, 재생 서비스는 Node.js와 Python 도구를 사용합니다. [소스 검토 기록](docs/source-review.ko.md) · [라이선스](LICENSE) · [서드파티 라이선스](THIRD_PARTY_LICENSES)
