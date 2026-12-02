# MyTube · 마이튜브

휴대폰 테더링으로 사용하는 BMW iDrive 7(MGU, ID7)용 유튜브 앱입니다. 홈, 검색, 구독, 나중에 볼 동영상, 재생목록과 재생 화면을 iDrive 컨트롤러와 터치로 탐색할 수 있습니다. 기본 표시 언어는 한국어이며, 기본 영상 화질은 480p입니다. 주행 중 영상이 표시되지 않는 설정이 기본값입니다.

[JustAnotherPU/RideTube](https://github.com/JustAnotherPU/ridetube)를 기반으로 만든 비공식 실험판입니다. BMW, Google 또는 YouTube의 공식 앱이 아닙니다.

## 화면 미리보기

1920×720 iDrive 7 레이아웃을 기준으로 실제 앱의 그리기 코드에 데모 데이터를 넣어 렌더링했습니다. 실차 촬영 사진은 아닙니다.

![마이튜브 한국어 홈 화면](docs/previews/home-ko.png)

![마이튜브 한국어 재생 화면](docs/previews/player-ko.png)

스틸 이미지는 *Big Buck Bunny*에서 프레임을 추출해 크기를 조정했습니다. © 2008 Blender Foundation / www.bigbuckbunny.org. [작품 및 이용 조건](https://peach.blender.org/about/) · [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/)

## 차량에서 설치

1. 차량에서 휴대폰 테더링을 연결한 뒤 **MGU Store → Settings → Add source**를 엽니다.
2. `AzureSwallow/bmw-mytube`를 입력하고 **main 브랜치**를 선택합니다.
3. 스토어에 표시되는 **MyTube / 마이튜브**를 설치합니다. 차량이 이 저장소의 앱 소스를 받아 기존 차량 앱의 SDK를 사용해 패키지를 빌드합니다. 재생 서비스는 같은 저장소에서 함께 설치합니다.
4. 의존성 목록에 **Node.js 22**가 없다면, Store 소스에 `JustAnotherPU/mgu-apps`의 **Releases**를 추가하고 다시 확인합니다. 기본 소스의 `mgu-render`, `mgu-python`, `mgu-inputgate`도 필요합니다.

앱과 서비스는 각각 `driveview`, `driveview-d`로 설치됩니다. 원본과 일부 BMW 미디어 자원 및 영상 공유 메모리 경로를 함께 사용하므로 두 앱의 재생 서비스를 동시에 사용하지 마세요. 첫 실차 검증은 주차 상태에서 진행해 주세요.

[MGU Store의 브랜치 설치 형식](https://github.com/robertnisipeanu/mgu-store/blob/main/docs/PUBLISHING.md#3-repo-tree)

## 첫 시험판의 재생 변경

- 영상의 조각 위치를 찾는 동안 첫 재생에 필요한 오디오도 병행해서 받습니다.
- iDrive 포커스가 0.5초 동안 재생 가능한 타일에 머무르면 해당 영상의 스트림 주소를 미리 조회합니다. 다른 영상을 누르면 앞서 진행 중이던 조회를 취소합니다.
- Wi-Fi로 인식되는 휴대폰 핫스팟에서도 첫 설정은 480p입니다. 360p, 720p, 자동 선택을 설정에서 바꿀 수 있습니다.
- 재생 시작 진단은 서비스 로그에 누적 시간으로 기록합니다. `resume_lookup`은 이어 보기 조회, `stream_lookup`은 스트림 주소와 기본 정보, `audio_ready`는 재생 가능한 오디오, `media_ready`는 초기 재생 조건 충족, `decoder_launch`와 `decoder_ready`는 디코더 시작과 입력 준비, `decoder_frame_sample`은 2초 간격의 통계에서 첫 출력 프레임을 확인한 시점입니다. 실제 화면에 처음 표시된 시각은 차량에서 따로 측정합니다. 이 진단은 기본 구성에서 외부로 전송되지 않습니다.

실차 테더링에서 체감한 기존 10~20초는 비교 기준입니다. 이 첫 시험판의 차량 재생 시간은 아직 측정하지 않았습니다.

## 디코더와 설치 크기

영상은 압축된 H.264 또는 VP9 스트림으로 들어옵니다. iDrive 화면에 표시하려면 이 스트림을 프레임으로 풀고, BMW 미디어 플레이어의 오디오 시간에 맞춰야 합니다. MyTube는 이를 위해 차량 펌웨어의 Intel Media SDK와 VA-API를 호출하는 작은 C++ 프로그램 하나를 사용합니다. 별도 범용 코덱팩 없이 설치합니다.

Python에서도 네이티브 바인딩으로 같은 하드웨어를 호출할 수 있지만, 차량용 바인딩과 렌더러에 프레임을 넘기는 코드가 여전히 필요합니다. 현재 앱은 BMW 미디어 플레이어에 오디오를 맡기고, 디코더가 보낸 영상 프레임은 mgu-render가 표시합니다.

디코더 배포 파일에서 실행과 무관한 디버그 정보를 제거해 약 1.18 MB를 약 104 KB로 줄였습니다. 실행 코드와 차량에서 불러오는 라이브러리는 동일합니다. 소스상 디코더는 초기 오디오와 영상 준비 이후에 실행되므로 단계별 로그를 보면 테더링 지연과 디코더 초기화를 구분할 수 있습니다.

## 개발 구조와 참고 저장소

언어 선택과 차량 내 빌드 구성은 [소스 검토 기록](docs/source-review.ko.md)에 정리했습니다. 원본 저작권, 라이선스, 번역 공헌 및 서드파티 이용 조건은 [LICENSE](LICENSE), [THIRD_PARTY_LICENSES](THIRD_PARTY_LICENSES), [RideTube 원본](https://github.com/JustAnotherPU/ridetube#contributors)을 참고하세요. 이 저장소의 수정 소스는 GPL-3.0-or-later로 공개합니다.
