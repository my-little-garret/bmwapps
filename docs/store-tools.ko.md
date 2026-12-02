# iDrive 7 공용 도구

MyTube의 Store 소스는 앱(`driveview`)과 전용 재생 서비스(`driveview-d`)를 제공합니다. 공용 도구는 차량에 설치된 호환 버전을 재사용합니다. 원본 RideTube도 같은 설치 ID와 최소 버전을 사용하므로, 현재 RideTube가 정상 재생되는 차량이라면 일반적으로 MyTube 소스만 추가하면 됩니다. [RideTube 설치 문서](https://github.com/JustAnotherPU/ridetube#requirements) · [RideTube 서비스 의존성](https://github.com/JustAnotherPU/ridetube/blob/main/native/jap-ridetube-d/component.json)

공용 도구가 빠져 있을 때는 차량의 MGU Store를 확인합니다. Store는 이미 등록된 소스에서 요구 버전을 찾습니다.

| 도구 | 최소 버전 | MGU Store 소스 |
| --- | --- | --- |
| 기본 설치기 `mgu-deploy` | 0.7.0 | [robertnisipeanu/mgu-store](https://github.com/robertnisipeanu/mgu-store), Store 기본 소스 |
| GPU 렌더러 `mgu-render` | 0.6.11 | [robertnisipeanu/mgu-store](https://github.com/robertnisipeanu/mgu-store), Store 기본 소스 |
| Python 3.12 `mgu-python` | 1.0.2 | [robertnisipeanu/mgu-store](https://github.com/robertnisipeanu/mgu-store), Store 기본 소스 |
| iDrive 컨트롤러 연결 `mgu-inputgate` | 1.0.0 | [cauliflowermossgrape/idrive7-apps](https://github.com/cauliflowermossgrape/idrive7-apps), Store 기본 앱 소스 |
| Node.js 22 `jap-node22` | 22.23.4 | [JustAnotherPU/mgu-apps](https://github.com/JustAnotherPU/mgu-apps/releases/tag/catalog), **Releases** |

Node.js 22가 스토어에 보이지 않을 때만 `JustAnotherPU/mgu-apps`를 추가하고 **Releases**를 선택해 목록을 새로 고칩니다. 기존 설치의 업데이트는 MGU Store가 해당 도구의 설치 출처에서 찾습니다. 컨트롤러 도구 설치 후 Store에 재시작 대기가 표시되면 차량 화면을 재시작하세요.
