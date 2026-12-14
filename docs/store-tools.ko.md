# iDrive 7 공용 도구

MyTube의 Store 소스는 앱(`driveview`)과 전용 재생 서비스(`driveview-d`)를 제공합니다. 공용 도구는 차량에 설치된 호환 버전을 재사용하고, 없으면 Store 기본 소스에서 함께 설치됩니다. 원본 RideTube와 달리 Node.js 22는 요구하지 않습니다(재생 서비스 0.1.16부터 이미 설치돼 있으면 썸네일 변환과 예비 조회에 사용). [RideTube 설치 문서](https://github.com/JustAnotherPU/ridetube#requirements) · [RideTube 서비스 의존성](https://github.com/JustAnotherPU/ridetube/blob/main/native/jap-ridetube-d/component.json)

공용 도구가 빠져 있을 때는 차량의 MGU Store를 확인합니다. Store는 이미 등록된 소스에서 요구 버전을 찾습니다.

| 도구 | 최소 버전 | MGU Store 소스 |
| --- | --- | --- |
| 기본 설치기 `mgu-deploy` | 0.7.0 | [robertnisipeanu/mgu-store](https://github.com/robertnisipeanu/mgu-store), Store 기본 소스 |
| GPU 렌더러 `mgu-render` | 0.6.11 | [robertnisipeanu/mgu-store](https://github.com/robertnisipeanu/mgu-store), Store 기본 소스 |
| Python 3.12 `mgu-python` | 1.0.2 | [robertnisipeanu/mgu-store](https://github.com/robertnisipeanu/mgu-store), Store 기본 소스 |
| iDrive 컨트롤러 연결 `mgu-inputgate` | 1.0.0 | [cauliflowermossgrape/idrive7-apps](https://github.com/cauliflowermossgrape/idrive7-apps), Store 기본 앱 소스 |

MyTube 0.1.4(재생 서비스 0.1.3)부터 Node.js 22(`jap-node22`)는 필요하지 않습니다. RideTube를 지울 때 Store가 Node.js 22도 함께 지울지 물으면, 남겨 두면 재생 서비스 0.1.16 이상이 계속 사용합니다. 위 도구는 모두 Store 기본 소스에 있으므로 `JustAnotherPU/mgu-apps` 같은 소스를 추가할 필요가 없습니다. 기존 설치의 업데이트는 MGU Store가 해당 도구의 설치 출처에서 찾습니다. 컨트롤러 도구 설치 후 Store에 재시작 대기가 표시되면 차량 화면을 재시작하세요.
