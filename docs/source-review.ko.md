# BMW iDrive 7 커스텀 앱 소스 검토

## RideTube에서 사용하는 언어

| 부분 | 언어와 실행 위치 | MyTube의 수정 위치 |
| --- | --- | --- |
| 차량 화면, iDrive 컨트롤러·터치, 재생 UI | JavaScript, iDrive 7 내장 Node.js 8 | [앱 화면](../apps/mytube/main.js), [재생 상태](../apps/mytube/yt.js) |
| 재생 관리, BMW 미디어 플레이어 연결, 피드·검색·계정·썸네일 | JavaScript, iDrive 7 내장 Node.js 8 (MyTube 0.1.4부터 Node.js 22 불필요, 재생 서비스 0.1.16부터 있으면 썸네일에 사용) | [재생 서비스](../native/driveview-d/ytd.js) |
| YouTube 스트림 조회, 오디오·영상 수신, 버퍼 | Python, 차량의 `mgu-python`과 yt-dlp | [스트림 수신기](../native/driveview-d/ytfetch.py) |
| H.264·VP9 디코딩, 렌더러에 프레임 전달 | C++ 네이티브 프로그램 | [영상 디코더](../native/ytdec/) |
| 설치 파일과 차량 UI 리소스 생성 | Python 중심 빌드, JSON 앱·서비스 설정 | [빌드 스크립트](../kit/tools/build.py), [Store 등록 파일](../mgu-repo.json) |
| 한국어 문자열 및 GPU 글꼴 | JSON 번역 사전과 사전 생성한 Noto Sans CJK KR 글리프 아틀라스 | [번역 사전](../kit/runtime/locales/ko.json), [글꼴 생성 스크립트](../kit/tools/bake_korean.py) |

검토 기준은 [RideTube의 공개 소스](https://github.com/JustAnotherPU/ridetube/tree/3aa3667ee1e3d3543cb69e4885b1dc6fd28632b2)입니다.

## akakingj/myapp-id7에서 확인한 것

- `apps/` 아래에 21개 앱 폴더가 있습니다. 차량 프로필과 물컵 앱에서 `main.js`가 차량 데이터와 화면을 연결하고, `app.json`이 앱 ID, 설정, 차량 신호를 선언합니다. 공용 `kit/runtime`이 컨트롤러 탐색, 설정과 GPU 화면을 처리합니다. [차량 프로필](https://github.com/akakingj/myapp-id7/tree/46f56c7147e6640d15918ba7d797d0ef69effa92/apps/car_profile) · [물컵](https://github.com/akakingj/myapp-id7/tree/46f56c7147e6640d15918ba7d797d0ef69effa92/apps/ak_water_cup)
- 차량 프로그램은 대체로 JavaScript입니다. 공통 GPU 렌더러는 C/OpenGL ES 2를 쓰고, 가상 엔진음처럼 별도 시스템 기능이 필요한 앱은 네이티브 구성 요소를 함께 둡니다. Python 빌더는 차량 앱의 JSON 선언과 JavaScript를 설치 패키지로 묶습니다. [저장소 설명](https://github.com/akakingj/myapp-id7/blob/46f56c7147e6640d15918ba7d797d0ef69effa92/README.md) · [가상 엔진음](https://github.com/akakingj/myapp-id7/tree/46f56c7147e6640d15918ba7d797d0ef69effa92/apps/active_sound)
- 브랜치 설치 명세에서 `app.json`을 읽고 `kit/tools/build.py`로 앱을 빌드합니다. 스토어가 차량의 SDK를 작업 폴더에 넣고, 결과물을 `dist/{id}@{version}.tgz`에서 찾습니다. 해당 저장소는 이 파일 이름과 맞도록 차량용 한국어 패키지의 버전 뒤에 언어 접미사를 붙이지 않습니다. MyTube는 하나의 다국어 패키지에서 한국어를 기본으로 선택하므로 기본 버전과 파일 이름이 일치합니다. [브랜치 설치 명세](https://github.com/akakingj/myapp-id7/blob/46f56c7147e6640d15918ba7d797d0ef69effa92/mgu-repo.json) · [언어별 버전 처리](https://github.com/akakingj/myapp-id7/blob/46f56c7147e6640d15918ba7d797d0ef69effa92/kit/tools/localize.py#L48)
- GPU 화면의 한글은 번역 사전만 추가하면 끝나지 않습니다. 해당 글자가 아틀라스에 들어 있어야 하고, 차량 HMI의 정적 문자열도 한국어 테이블로 내보내야 합니다. MyTube는 RideTube의 한국어 사전과 아틀라스를 사용하며, 차량 HMI가 한국어일 때 선택하는 `ko_KR` 리소스도 포함합니다. 앱의 화면과 `ko_KR` 리소스는 따로 검증합니다. [한국어 빌드·미리보기](https://github.com/akakingj/myapp-id7/blob/46f56c7147e6640d15918ba7d797d0ef69effa92/README.ko.md)

MyTube에서 재사용하는 구현은 GPL-3.0-or-later인 RideTube 소스와 그 서드파티 구성품입니다. 위 저장소는 차량 내 빌드 형식, 한국어 리소스와 렌더링 구조를 비교하는 데 참고했습니다.

## 차량용 재생 도구의 구성

[`component.json`](../native/driveview-d/component.json)은 패키지에 들어가는 파일과 의존성을 선언합니다. `prebuilt/ytdec`는 RideTube 공개 서비스 패키지에서 디버그 정보만 제거한 파일입니다. 로드 세그먼트의 코드·데이터와 동적 라이브러리 목록은 원본과 대조했습니다. `prebuilt/ytdlp.pyz`는 공식 yt-dlp zipapp에서 Python 3.12용으로 사전 컴파일한 모듈, EJS 리소스와 버전 정보를 묶은 파일입니다. 디코더의 대응 소스는 [native/ytdec](../native/ytdec/)에, yt-dlp 생성 방식과 출처는 [빌드 스크립트](../native/driveview-d/tools/build_pyz.sh) 및 [서드파티 고지](../THIRD_PARTY_LICENSES)에 있습니다.

| 파일 | SHA-256 |
| --- | --- |
| `ytdec` | `89924002d833f3e97dc255e8a7060974a05a5218ef3ad4a1071938017785684f` |
| `ytdlp.pyz` | `d271213d98ebc50e3dc3f3c6435a36ac053800760998b31dc9e66b75eccaa0cf` |
