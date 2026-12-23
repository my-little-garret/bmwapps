# MyTube 0.1.28 · 재생 서비스 0.1.21

분할 화면의 CarPlay 지도가 갑자기 작아진 문제를 고쳤습니다(사용자 보고, 2026-12-23 사진 IMG_6355·QR 로그).

- **분할 지도가 칸의 왼쪽 위에 작게 나옴**
  - **원인:** 마이튜브가 아니라 Maps on cluster(waze-on-cluster)의 업데이트로 스트림이 바뀌었습니다(QR 로그 `wocver=0.20.0`). 0.18.0부터 CarPlay 패치가 휴대폰에 화면 영역(view area)을 알립니다. 그래서 휴대폰이 보내는 계기판 스트림이 1088×480에서 1920×720 한 장으로 커졌고, 지도는 그 안의 활성 영역(보통 0,0의 1088×480)에만 그려지며 나머지는 검은색입니다. 지도 수신기는 받은 그림 전체를 816×360에 맞춰서, 지도가 폭 57%(462×204)로 줄었습니다.
  - **수정:** 수신기가 Maps on cluster의 CarPlay 패치가 쓰는 `/run/waze-on-cluster/layouts/carplay.session`(영역 목록)과 `carplay.active`(지금 영역)를 읽고(`map/view_area.h`), 그 영역만 VPP로 잘라 816×360으로 만듭니다(`Decoder::set_area`). 영역은 그림이 목록의 스트림 크기일 때만 씁니다. 그래서 0.17 이하의 1088×480 스트림과 순정 스트림은 예전 그대로 전체를 씁니다. 재생 중 영역이 바뀌면(다른 앱이 계기판 지도를 자기 배치로 쓸 때) 디코더는 그대로 두고 VPP만 다시 설정합니다. 스트림 크기가 바뀌면 새 시퀀스로 다시 시작합니다.
- **키프레임 요청이 차에서 동작하지 않던 문제(0.1.26의 결함):** 요청 폴더(`/run/waze-on-cluster/keyframe`)의 소유자를 root로 가정했습니다. 실제로는 Maps on cluster 서비스 계정(`hmi_5000`)의 폴더라 늘 `kf=off`였고 요청을 보낸 적이 없습니다. 이제 root 또는 Maps on cluster 실행 폴더와 같은 소유자의 폴더를 씁니다. 다른 계정의 폴더에 쓰는 것이므로 폴더를 연 뒤 그 안에 새 파일로만 만들고(`O_EXCL`), 놓여 있던 링크는 따라가지 않습니다. 디코더가 시퀀스를 포기한 경우(연속 30개 실패)에도 요청합니다.
- **기록:** 수신기 상태 줄에 휴대폰 그림 크기 `src`와 지도 영역 `view`를 더했고, 앱 로그(QR 로그)에도 바뀔 때 남깁니다. 재생 서비스의 요약 줄 검사와 최소 버전(0.1.21)을 맞췄습니다.
- **계기판 가운데 지도:** 이번 QR 로그에서 이유가 확인됐습니다. `wocmap=starting wocwhy=stock-slot`, 즉 BMW 순정 지도가 계기판 가운데 자리를 차지해 Maps on cluster가 기다리는 상태입니다. 마이튜브는 계기판에 아무것도 보내지 않으므로 이 버전에서 바뀐 것은 없습니다.
- **시험**
  - `decoder_area_test.cpp`(새로 추가): 실제 `decoder_msdk.cpp`를 픽셀을 만드는 모의 Media SDK로 돌립니다. 1920×720 그림을 통째로 쓰면 지도가 463×204로 나와 사진과 같고, 영역을 쓰면 816×360을 채웁니다. 재생 중 영역 변경, VPP가 거부할 때의 복구, 1088×480 ↔ 1920×720 전환도 확인합니다.
  - `map_receiver_test.sh`: 영역 목록·활성 영역 읽기, 재생 중 전환, 목록이 없거나 틀리거나 끝난 CarPlay의 것일 때 전체 사용, 다른 계정의 요청 폴더(root로 실행할 때), 링크를 따라가지 않음, 디코더가 포기한 뒤 복구.
  - `test_ytd.js`, 앱 시험: 새 필드가 요약과 로그에 실리고 형식이 틀리면 `unknown`.
- `prebuilt/mytube-map`은 저장소의 빌드 이미지(Ubuntu 18.04·gcc 7.5)로 다시 만들었습니다. `ytdec`는 `set_area`를 부르지 않아 동작이 같으므로 바이너리는 그대로입니다.

# MyTube 0.1.27

재생 화면 위쪽의 화면 배치 버튼을 0.1.26 크기의 65 %로 줄였습니다(사용자 요청, 2026-12-19: 너무 큼). 재생 서비스는 바뀌지 않았습니다(0.1.20 그대로).

- **배치 버튼 크기:** `LAYOUT_PX`를 100 × 72에서 65 × 47 px로 바꿨습니다(차량 화면 픽셀, 약 8.3 × 6.0 mm). 분할 화면과 전체 화면에서 같은 크기이고, 아이콘·테두리·간격도 같은 비율로 줄어듭니다. 누르는 영역은 0.1.26과 같은 방식으로 화면 위쪽 끝부터 버튼 아래까지라, 그림보다 위아래로 넓습니다(분할 화면 약 71 px, 전체 화면 약 97 px 높이).
- **시험:** 분할·전체 화면의 버튼 폭 65 px, 누르는 높이 47 px 이상을 확인합니다. 크기를 0.1.26 값으로 되돌린 사본에서는 이 시험이 실패합니다. 버튼 순서 비교는 소수 반올림 오차를 허용합니다(분할 화면에서 한 칸이 페이지 좌표로 54.17 px).

# MyTube 0.1.26 · 재생 서비스 0.1.20

분할 화면의 화면 배치 버튼을 키우고, 화면 배치를 바꾼 뒤 분할 화면의 CarPlay 지도가 깨지던(번지던) 문제를 고쳤습니다(사용자 보고, 2026-12-19 사진·QR 로그). 계기판 가운데 지도가 안 보이던 원인을 가릴 수 있도록 Maps on cluster의 상태도 기록합니다.

- **분할 화면의 배치 버튼:** 분할 화면은 컨트롤 전체를 절반 크기로 그려서, 세 칸 버튼 한 칸이 화면에서 약 42 × 31 px(폭 5 mm 남짓)였습니다. 이제 버튼 크기를 차량 화면 픽셀로 정합니다(`LAYOUT_PX` 100 × 72 px, 약 12.7 × 9.1 mm). 그래서 분할 화면과 전체 화면에서 같은 크기입니다(전체 화면은 84 × 62에서 조금 커짐). 아이콘도 함께 커지고, 인터넷 안내 줄은 버튼의 누르는 영역 아래로 내려갑니다.
- **화면 배치를 바꾼 뒤 분할 지도가 번짐**
  - **원인:** 지도 수신기(`mytube-map`)는 AVB 콜백 스레드에서 받은 패킷을 socketpair(`SO_SNDBUF` 512 KiB)로 디코드 루프에 넘겼습니다. 커널이 이 버퍼에 담는 양은 1.4 KB 패킷 약 185개, 계기판 스트림으로 0.2초 남짓입니다. 화면 배치를 바꾸면 영상 디코더(ytdec)가 새 크기로 다시 뜨면서 같은 GPU에서 키프레임부터 따라잡기 디코딩을 합니다(QR 로그 04:07:50, 04:08:22 등 `rect … ytdec … restart`). 그동안 지도 디코딩이 밀리면 버퍼가 넘쳐 패킷을 잃었습니다. 휴대폰은 스트림을 시작할 때만 키프레임을 보내므로, 잃은 부분은 휴대폰이 그 영역을 다시 그릴 때까지 번진 채 남았습니다(사진 IMG_6319). 시험에서 디코딩을 1초 멈추고 패킷 1,604개를 보내면 이전 수신기는 548개만 디코더에 넘겼습니다.
  - **수정 1:** 패킷을 프로세스 안의 큐(`map/packet_queue.h`, 4,096개 또는 6 MiB, 약 4초)에 담습니다. Maps on cluster(waze-on-cluster)가 같은 스트림에 쓰는 크기입니다. 같은 시험에서 손실 0개입니다.
  - **수정 2:** 그래도 패킷을 잃으면(RTP 순서 번호가 비면) 0.5초 뒤 휴대폰에 키프레임을 요청합니다(`map/keyframe_ask.h`). Maps on cluster 0.16.10부터 있는 CarPlay 패치의 요청 통로(`/run/waze-on-cluster/keyframe/request`에 `keyframe <번호>`를 써서 rename)를 그대로 씁니다. 마이튜브 번호는 900000001부터라 CarPlay 기록에서 구별됩니다. 간격은 Maps on cluster와 같습니다(즉시, 2·4·8초 뒤, 이후 15초마다, 60초 안에 다시 손실되면 간격 유지). 키프레임(IDR)이 오면 멈춥니다. 요청 폴더가 없으면(Maps on cluster가 없거나 0.16.10 이전) 아무것도 쓰지 않습니다.
  - **함께 고쳐진 것:** 수신기가 스트림 중간에 붙어 SPS를 못 본 경우(`no-keyframe`, 0.1.24의 "카플레이 지도 시작 신호를 놓침")에도 1초 뒤 같은 요청을 보냅니다. 그래서 설정에서 화면 분할을 껐다 켜도 CarPlay를 다시 연결하지 않아도 됩니다. 요청한 동안 지도 칸 안내는 "휴대폰에 다시 요청하는 중"입니다.
- **계기판 가운데 지도:** 계기판 지도는 Maps on cluster가 그리고, 마이튜브는 계기판에 아무것도 보내지 않습니다. Maps on cluster의 수신 큐는 약 4초라 위 손실은 계기판 지도에 생기지 않습니다. 지난 QR 로그에는 그때 Maps on cluster가 지도를 왜 내렸는지 남지 않아 원인을 확정하지 못했습니다. 그래서 수신기 상태 줄에 Maps on cluster의 `status.json` 상태(`wocmap`: showing, idle, starting, frozen, error, off)와 이유(`wocwhy`: bmw-route, cluster-off, alert, stock-slot, app-slot, frozen, host-hidden, lost, waiting, no-renderer, other), 버전(`wocver`)을 더했습니다. 앱은 재생 중 5초마다 읽어 바뀌면 로그(QR 로그)에 남깁니다. 손실(`lost`, 그중 큐에서 버린 `drop`)과 키프레임 요청 수(`kf`)도 같은 줄에 남습니다(손실만 바뀌면 30초에 한 번).
- 재생 서비스의 QR 로그 요약 줄(`map … receiver=`)이 새 필드를 받아들입니다. 앱의 재생 서비스 최소 버전을 0.1.20으로 올렸습니다(`mgu-repo.json`).
- **시험**
  - `map_receiver_test.sh`: 디코딩이 1초 멈춘 동안 1,500개가 몰려도 손실 0, 패킷 하나를 잃으면 손실 1·요청 1(휴대폰 흉내가 키프레임으로 답함), 요청 폴더가 없으면 요청 없음, 중간 합류는 요청 후 지도 표시, 답이 없으면 2·4초 뒤에만 다시 요청, Maps on cluster 상태·이유·버전 읽기.
  - 앱 시험: 분할·전체 화면의 버튼 크기(100 × 72 px 이상), 요청 중 안내 문구, 수신기 상태가 로그에 남는지(바뀔 때만, 손실은 30초에 한 번).
  - `test_ytd.js`: 새 필드가 있는 수신기 줄이 요약에 그대로 실리고, 형식이 틀리면 `unknown`.
  - 고친 곳(버튼 크기, 요청 중 안내, 상태 기록, 서비스의 줄 검사)을 하나씩 되돌린 사본에서 새 시험이 실패하고, 이전 수신기는 1초 멈춤 시험에서 패킷 1,056개를 잃는 것을 확인했습니다.
- `prebuilt/mytube-map`은 저장소의 빌드 이미지(`native/ytdec/docker/Dockerfile`, Ubuntu 18.04·gcc 7.5)로 다시 만들었습니다. 차량 라이브러리 ABI 검사(가져오는 함수 26개)를 통과했고, 요구하는 glibc 2.14·GLIBCXX 3.4.21·CXXABI 1.3.9는 이전 바이너리와 같습니다.

# MyTube 0.1.25

재생 화면 버튼을 정리하고, 화면 분할을 전체 화면으로 바꿨다가 다시 분할하면 CarPlay 지도가 사라지던 문제를 고쳤습니다(사용자 보고, 2026-12-18 사진·QR 로그). 재생 서비스는 바뀌지 않았습니다(0.1.19 그대로).

- **분할 → 전체 → 분할 후 "카플레이 지도 시작 신호를 놓침"**
  - **원인:** 앱은 hello의 `splitMap`을 "지금 분할 배치인가"로 보냈습니다. 그래서 재생 화면에서 전체를 누르면 재생 서비스가 지도 수신기(`driveview-map.service`)를 멈췄고(QR 로그 09:01:32 `map receiver off`), 다시 분할하면 새로 띄웠습니다(09:03:10). CarPlay는 SPS·PPS·키프레임을 연결할 때만 보내므로 새 수신기는 `no-keyframe`에 머물렀습니다(09:03:14부터 약 9분, CarPlay 재연결 안내).
  - **수정:** 재생 화면의 전체 버튼은 숨은 설정 `split_keep_map`을 켜고, 이 동안 `splitMap`을 계속 `true`로 보냅니다. 수신기는 전체 화면에서도 계속 받으므로 다시 분할하면 바로 지도가 나옵니다. 설정 시트에서 **화면 분할**을 **끔**으로 바꾸거나, 주행 중 동영상이 꺼지면 예전처럼 수신기를 멈춥니다.
- **위쪽 줄:** 질문하기, 댓글, 다운로드, 휴대폰에서 버튼을 없앴습니다. 위쪽 줄에는 뒤로·제목과 화면 분할 세 칸만 남고, 세 칸은 줄 오른쪽 끝(위쪽 선 끝)에 붙습니다. 이 버튼으로만 열리던 앱 쪽 화면(댓글/질문 옆 창, 휴대폰 QR 카드, 재생 화면의 다운로드·삭제)과 그 터치·터치패드 스크롤 처리도 지웠습니다. 재생 서비스의 해당 명령과 보관함·자동 다운로드는 그대로입니다.
- **가운데 줄 간격:** 닫기(왼쪽 끝 고정), 반복(왼쪽 끝 + 330), 10초 뒤로(가운데 − 210), 화질(오른쪽 − 330), 확대(오른쪽 − 150)가 서로 다른 기준이어서, 특히 분할 화면에서 간격이 들쭉날쭉했습니다(사진: 닫기–반복 약 105, 반복–10초 약 67, 10초–재생 약 118 px). 이제 재생 버튼을 가운데 두고 일곱 칸을 같은 간격(190, HMI 뒤로 칸에 닿으면 그만큼 좁힘)으로 놓습니다. 없는 버튼(라이브의 ±10초, 반복 불가)은 칸만 비웁니다.
- **시험:** 가운데 줄이 같은 간격·같은 높이·재생 버튼이 영상 가운데인지, 위쪽 줄이 뒤로와 세 칸뿐인지(모든 기능이 있는 서비스에서도), 전체 버튼 뒤에도 수신기가 유지되고 설정의 끔에서만 멈추는지.

# MyTube 0.1.24 · 재생 서비스 0.1.19

화면 분할(전체 / 지도 | 영상 / 영상 | 지도)을 설정에 들어가지 않고 재생 화면에서 바로 바꿀 수 있게 했습니다(사용자 요청, 2026-12-18).

- **재생 화면 버튼**(앱 `drawFull`): 위쪽 줄 오른쪽, 휴대폰에서(·다운로드·댓글·질문하기) 버튼 왼쪽에 세 칸 버튼을 넣었습니다(`ov:lay:off`, `ov:lay:map-left`, `ov:lay:map-right`).
  - 각 칸은 화면 모양 아이콘입니다. 테두리 안 ▶는 전체 화면, 채운 반쪽(위치 표시)은 지도, ▶ 반쪽은 영상입니다. 지금 배치는 accent 색으로 칠합니다.
  - 누르면 설정 `screen_split`을 바꿉니다. 그래서 지도 수신기(hello `splitMap`), 지도·영상 칸, 설정 시트가 설정 시트에서 바꿀 때와 똑같이 따라갑니다.
  - 설정과 같은 조건(주행 중 동영상 켬 + 동의)에서 재생 화면에 영상이 있을 때만 보입니다. 댓글·질문 창이 열려 위쪽 줄에 자리가 없으면(제목 자리가 60 미만) 그동안 숨깁니다.
  - 분할 화면에서는 컨트롤이 약 0.6배로 그려집니다. 그래서 칸마다 누르는 영역을 화면 맨 위부터 줄 아래 24까지 넓혔습니다(인터넷 안내 줄 y=112와 겹치지 않음).
  - 컨트롤러 키에 들어가고, 컨트롤이 숨겨져 있을 때도 키가 유지됩니다(`ovKeys`).
- **재생 중 영상 크기 변경**
  - 영상 디코더 크기(`rect`)는 재생을 시작할 때 정해졌습니다. 그래서 재생 중에 전체 ↔ 분할을 바꾸면, 분할로 시작한 영상은 전체 화면에서 반쪽 비율 그림으로 작게 나오고, 반대도 마찬가지였습니다.
  - 재생 서비스에 `rect{rect}` 명령(능력 `rect`)을 추가했습니다. 확대/축소(`fill`)처럼 ytdec만 현재 시각에서 새 `--rect`로 다시 띄우고, 소리와 받기는 그대로입니다. 이후 화질 변경 등으로 다시 받을 때도 새 크기를 씁니다. 같은 크기, 형식이 틀린 값, 재생 중이 아닐 때는 아무것도 하지 않습니다.
  - 앱의 `fitPicture`는 분할 설정이 바뀔 때(재생 화면이든 설정 시트든) 새 크기를 보냅니다. 서비스가 재생을 준비하는 초기에 보낸 명령은 무시될 수 있어서, 재생 상태 이벤트(playing, paused) 때 같은 크기를 한 번 더 보냅니다. 같은 크기는 서비스가 무시합니다. 지도 | 영상 ↔ 영상 | 지도는 크기가 같아 아무것도 보내지 않습니다.
- 앱의 재생 서비스 최소 버전을 0.1.19로 올렸습니다(`mgu-repo.json`).
- **시험**
  - `test_ytd.js`: 재생 중 `rect`로 ytdec가 새 크기와 같은 확대 모드로 현재 시각에서 다시 뜨는지, 같은 크기·잘못된 값·정지 상태에서는 아무 일도 없는지, 소리 쪽 받기가 다시 시작되지 않는지. caps에 `rect`.
  - 앱 시험: 세 버튼의 위치(영상 칸 안, 위쪽 줄, 휴대폰에서 버튼 왼쪽, 순서), 누르면 설정·영상 칸·지도 칸·지도 수신기가 바뀌는지, 크기 전송(상태 이벤트 때 다시 보냄, 전체 ↔ 분할 때만, 좌우 전환은 없음), `rect` 능력이 없는 서비스에는 보내지 않음.
  - 고친 곳(서비스 `rect` 처리, 설정 변경 때 크기 맞추기, 상태 이벤트 때 다시 보내기)을 하나씩 되돌린 사본에서 새 시험이 실패하는 것을 확인했습니다.

# MyTube 0.1.23 · 재생 서비스 0.1.18

영상마다 음량이 달라서, 같은 차량 음량(38)에서도 어떤 영상은 크고 어떤 영상은 작았습니다(사용자 보고, 2026-12-16). 이제 영상마다 비슷한 음량으로 재생합니다.

- **원인:** 차량 미디어 플레이어는 받은 소리 파일을 그대로 재생하고, 플레이어 인터페이스(`playFile`, `setTime`, 버튼)에는 음량 조절이 없습니다. YouTube가 측정한 음량은 영상마다 크게 다릅니다(2026-12-16 값: PSY 강남스타일 −7.3 LKFS, Rick Astley −13.0, YTN 리포트 −24.5). YouTube 웹 플레이어는 이 값으로 음량을 낮추지만, 마이튜브는 지금까지 그러지 않았습니다.
- **음량 기준값**(재생 서비스 `ytfetch.py`)
  - yt-dlp는 YouTube의 음량 정보를 버립니다. 그래서 `keep_loudness`가 player 응답에서 직접 읽습니다(`no_captions`와 같은 방식). 읽는 값은 `audioConfig.trackAbsoluteLoudnessLkfs`·`loudnessTargetLkfs`와 오디오 형식별 `loudnessDb`입니다.
  - `extract`가 이 값을 조회 결과(`mytube_loudness`)에 넣으므로, 미리 조회한 파일에도 남습니다.
  - `level_lkfs`는 yt-dlp가 고른 형식(itag, DRC 여부, 언어)의 값을 쓰고, 없으면 영상 전체 값을 씁니다.
  - 라이브는 YouTube가 값을 주지 않습니다. 이때는 처음 만든 파일(앞부분, 라이브는 약 1분 분량)의 음량을 `mtgain --measure`로 직접 잽니다.
- **음량 맞추기**(새 도구 `native/mtgain`, C, 차량용 정적 x86-64 바이너리)
  - AAC 프레임마다 각 채널의 `global_gain`을 같은 단계(1단계 = 1.505 dB)만큼 제자리에서 바꿉니다. 스케일팩터는 `global_gain`에서의 차이로 저장되므로 스펙트럼 전체가 함께 움직입니다.
  - 다시 인코딩하지 않습니다. 나머지 비트와 파일 크기는 그대로이고, 디코딩 결과는 원래 값의 정확히 2^(단계/4)배입니다(aacgain과 같은 방식).
  - 스케일팩터가 0~255(잡음 에너지는 −155~100)를 벗어나게 되는 프레임은 허용되는 만큼만 바꿉니다. 대역이 모두 0인 채널(무음 프레임)은 건드리지 않습니다.
  - AAC-LC가 아니거나 SBR(HE-AAC)이 있거나, 첫 64프레임 중 1/8 넘게 해석하지 못하면 파일을 그대로 둡니다.
  - `--measure`는 디코딩 없이 역양자화한 MDCT 스펙트럼으로 BS.1770 음량(K 가중, 400 ms 블록, −70 LKFS·−10 LU 게이트)을 계산합니다.
- **목표와 한도:** −16 LKFS가 목표입니다. 큰 영상은 필요한 만큼(최대 24 dB) 줄이고, 작은 영상은 최대 6 dB(4단계)까지만 키웁니다. YTN 리포트(피크 −4.4 dBFS)를 기준으로 +6 dB는 샘플의 0.0014 %가 넘치고, +9 dB는 0.019 %가 넘칩니다.
- **모든 파일을 같은 단계로**
  - `Level`이 한 번 정한 단계를 그 재생의 모든 소리 파일에 적용한 뒤 플레이어에 넘깁니다. 대상은 앞부분, 이어보기 앞부분, `audio.m4a`, 라이브 파일입니다.
  - 단계는 `<영상 폴더>/level.json`에 남겨, 화질 변경으로 다시 받은 파일도 같은 음량이 됩니다.
  - `mtgain`이 없거나 실패해도 재생은 그대로 진행됩니다.
  - QR 로그에 `audio level:` 줄로 기준값, 단계, 처리한 프레임 수, 걸린 시간이 남습니다.
- **설정**(앱): **음량 고르게: 동영상마다 비슷한 크기로 (다음 동영상부터)**, 기본값 켬.
  - 앱은 hello 뒤와 설정을 바꿀 때 `level{on}`을 보냅니다. 서비스가 `level` 능력을 알릴 때만 보냅니다.
  - 끄면 서비스가 수신기에 `--no-level`을 넘깁니다(재생과 다운로드 모두).
- 앱의 재생 서비스 최소 버전을 0.1.18로 올렸습니다(`mgu-repo.json`).
- **확인 결과(NAS)**
  - 실제 YouTube 오디오(형식 140) 5개: 모든 프레임을 해석했습니다. `--measure` 값은 ffmpeg ebur128과 0.05 LU 이내, YouTube 값과 0.1 LU 이내였습니다. ±4단계는 ffmpeg 디코딩 결과가 정확히 2배·1/2배였습니다.
  - ffmpeg 인코더 출력(M/S, 인텐시티 스테레오, PNS, TNS, 짧은 창, 모노 48 kHz, 5.1채널): 모두 같은 결과였습니다.
  - 처리 시간: 4분 곡 약 0.14초, 약 40분(39 MB) 0.85초.
- **시험**
  - `native/mtgain/test/test_mtgain.py` 6건: 모든 프레임 해석, 샘플 단위 정확도, 측정값, 범위 보호, 거절 시 파일 보존, 사용법.
  - `test_ytfetch.py` `Leveling` 8건: 응답 가로채기, 형식·DRC·언어별 값, 단계 계산, YouTube 값 적용과 폴더 유지, 직접 측정, 꺼짐·도구 없음·도구 실패, 이어보기·라이브 파일의 무음 구간, `audio_ranged`가 넘기는 앞부분. 온라인 시험은 실제 영상의 `level.json`과 결과 음량을 확인합니다.
  - `test_ytd.js`: `level` 명령과 `--no-level`, 새 연결에서 유지. caps에 `level`.
  - 앱 시험: hello 뒤와 설정 변경 때 `level` 전송(능력이 있는 서비스에만), 설정 항목.

# MyTube 0.1.22 · 재생 서비스 0.1.17

2026-12-14 차량 QR 로그(MyTube 0.1.21, 재생 서비스 0.1.16)에서 찾은 세 가지를 고쳤습니다.

- **이어보기 시작 때 소리가 늦던 문제**(재생 서비스): 오디오 앞부분 파일(`audio.head.m4a`)이 항상 0초부터 만들어졌습니다. 그래서 이어볼 지점이 그 안에 없으면 전체 오디오를 다 받을 때까지 소리가 나지 않았습니다(로그: 41분 영상 5분 20초에서 이어보기, 앞부분 3분 16초, 화면보다 소리가 약 8초 늦음).
  - 15초 이상 지점에서 시작하는 스트리밍 재생(이어보기, 그 지점의 화질 변경)은 `resume_head`가 m4a의 `sidx`로 그 지점 3초 앞 조각을 찾습니다.
  - 그 조각부터 연결 1개로 max(20초, 전체 파일 예상 다운로드 시간 × 1.5, 최대 90초)를 덮을 만큼 받습니다.
  - 앞부분 파일은 그 조각 시각까지 무음 AAC 프레임으로 채우고 이어서 실제 소리를 넣어, 플레이어 시간이 영상 시간과 같습니다. 그다음 전체 파일은 이전처럼 받습니다.
  - `audio_head`에 `from`(실제 소리가 시작하는 시각)을 붙였습니다. 앞부분 파일을 재생하는 동안 `from` 앞으로 이동하거나 그 앞에서 재개하면, 앞부분 끝을 지날 때처럼 전체 파일을 기다립니다. 시작 지점보다 뒤에서 시작하는 앞부분은 쓰지 않습니다.
  - `sidx`가 없거나, AAC-LC 1·2채널이 아니거나, 만들다 실패하면 이전처럼 0초부터의 앞부분을 씁니다.
  - NAS에서 실제 YouTube 오디오(형식 140) 4개로 확인했습니다. 앞부분 파일은 ffmpeg 엄격 검사를 통과했고, 같은 시각의 소리는 전체 파일과 샘플 단위로 같았으며, 그 앞은 무음이었습니다. 41분 영상 5분 20초 지점의 앞부분은 1.6초 만에 만들어졌습니다.
- **시작 대기**(재생 서비스·앱)
  - 재생의 주소 조회 완료를 조회 프로세스의 종료가 아니라 결과 줄(`info`)로 판단합니다. yt-dlp를 불러온 Python의 종료 시간만큼 `fetch`가 일찍 시작합니다.
  - 앱: 타일에 손가락이 닿는 순간 주소 조회를 시작합니다(키트 `ctx.onPageDown`). 지금까지는 컨트롤러로 타일에 0.5초 머물 때만 미리 조회했고, 로그상 차량은 터치로만 조작해 미리 조회가 한 번도 없었습니다.
  - 앱: 목록 화면(홈, 피드, 검색 결과, 채널 등)이 뜨거나 앱이 서비스에 다시 연결되면 `warm`을 보냅니다. 서비스는 로그인 상태에서 시청 기록의 이어보기 위치를 미리 받습니다(90초 보관, `prefetch`와 같은 캐시). 서비스가 `warm` 능력(caps)을 알릴 때만 보냅니다.
  - 차량에서 주소 조회가 왜 6초 걸리는지 알 수 있게 단계별 시간을 남깁니다.
    - `ytfetch.py`: `lookup: visionos 1234 ms; 1240 ms (spare: ready N ms after its start, then idle M ms)` 또는 `(cold: yt-dlp loaded in N ms)`
    - `ytd.js`: `startup lookup_done`, `startup fetch on a ready spare | a spare still loading | no spare`, `startup fetch_start`
  - 시청 페이지 요청을 건너뛰는 yt-dlp 옵션(`player_skip=webpage`)은 NAS 측정에서 일부 영상이 봇 확인으로 실패해 쓰지 않았습니다.
- **12 V 전압을 읽지 못하던 문제**(앱): 로그의 `battery voltage: no control unit answered`가 첫 읽기 1초 뒤에 찍혀, 어느 제어기도 응답을 기다리지 않고 끝났습니다. eDrive·Redline의 진단 사용법과 비교해 다음을 고쳤습니다.
  - 진단 통로를 앱 시작 때 엽니다(이전: 주차 중 재생할 때 첫 읽기에서). 통로가 사용 가능하다고 알린 뒤에만 읽고, 알리지 않는 차량은 20초 뒤에 읽습니다.
  - 요청에 대한 전송 계층의 답(`TasuErrorEnum`)을 확인합니다. `BUSY`·`TEMPORARILY_NOT_ACCEPTED`이면 다시 보내고(최대 4번), 그 밖의 오류는 그 제어기의 거절로 봅니다.
  - 배열 형태 객체로 오는 응답도 읽습니다.
  - 묻는 순서를 eDrive와 같게 했습니다: 엔진 0x12 `F442` → 엔진 0x12 OBD 01 `42`(F442를 거절하는 엔진 제어기) → 0x13 `F442` → 변속기 0x18 `F442` → 배터리 센서 0x12 `5853` → 차체 0x40 `F442`. 대기 시간도 eDrive와 같습니다(응답 1.5초, 응답 지연 1.5초, 요청 2초).
  - 진단 기록: 아무 곳도 응답하지 않으면 제어기별 결과(`no reply`, `NRC 31`, `transport: …`, `request failed: …`, `out of range (…)`)와 그동안 받은 응답 수를 한 줄로 남깁니다. 앱 실행마다 처음 받은 응답 3개는 16진수로 남깁니다. 같은 결과는 한 번만 남깁니다.
  - 보내는 요청은 여전히 읽기(0x22, OBD 01)뿐입니다.
- 앱의 재생 서비스 최소 버전을 0.1.17로 올렸습니다(`mgu-repo.json`). Store에서 마이튜브를 업데이트하면 재생 서비스도 함께 업데이트됩니다.
- 시험
  - `test_stream.py` `ResumeHead` 5건: 로컬 서버의 60초 AAC DASH 파일로 이어보기 지점 앞부분을 검사합니다. 같은 시각의 소리가 전체 파일과 같은지, 그 앞이 무음인지, 그 지점 앞의 오디오는 요청하지 않는지 확인합니다. 시작 가까이·끝 가까이, `sidx` 없음·채널 미지원·HTTP 오류, `audio_ranged`의 `from` 이벤트도 봅니다.
  - `test_ytfetch.py`: 조회 단계 줄.
  - `test_ytd.js`: 앞부분 파일의 `from` 처리(이어보기 재생, `from` 앞 이동 시 대기, 시작보다 뒤의 앞부분은 쓰지 않음), `info` 줄에서 `fetch` 시작과 단계 기록, `warm`(한 번만 조회, 응답 없음, 로그아웃이면 조회 안 함). caps에 `warm`.
  - `test_volt12.js`: 새 순서, OBD 01 42, 바쁨 후 재전송, 배열 형태 응답, 통로 사용 가능 대기, 제어기별 실패 이유와 응답 기록.
  - 앱 시험: 손가락이 닿는 순간 미리 조회(놓은 곳이 다르면 재생 안 함), `warm`은 능력이 있는 서비스에만.

# 재생 서비스 0.1.16 (MyTube 0.1.21 그대로)

- **시작 대기 단축**
  - 재생은 영상 4초분이 모이면 시작합니다(`startVideoMs`, 이전 6초). 오디오 앞부분 최소 길이는 20초입니다(`HEAD_MIN_MS`, 이전 30초). 남은 오디오의 예상 다운로드 시간 1.5배를 덮는 조건은 그대로라, 느린 회선이나 긴 영상에서도 앞부분이 모자라지 않습니다.
  - VP9(WebM) 영상의 첫 요청을 둘로 나눴습니다. 앞 약 6초 분량(`LEAD_MS`, 조각의 ms당 바이트로 계산)을 먼저 받고, 이어서 첫 범위의 나머지를 받습니다. 그래서 첫 조각(보통 10~13초 분량)을 끝까지 기다리지 않고 프레임을 바로 넘깁니다. MP4는 조각을 통째로만 쓸 수 있어 기존처럼 한 번에 요청합니다.
  - 스트리밍 중에는 오디오 앞부분이 준비된 뒤에도, 영상 시작분(4초, `VSTART_MS`)이 들어올 때까지 오디오가 연결 1개만 씁니다. 최대 4초(`HOLD_S`)이고, 받을 범위가 더 없으면 바로 끝냅니다.
  - 로그인 상태에서는 `prefetch`(타일에 포커스가 0.5초 머무름) 때 시청 기록의 이어보기 위치도 받아 둡니다(`Account.histPlaces`, 90초 보관, 실패는 미리 받기에만 15초 보관). 재생 요청은 보관된 기록을 바로 씁니다. 타일에 YouTube 위치(`at`)가 있으면 기록을 받지 않습니다.
  - 영상 디코더(ytdec)를 차량 오디오 연결(`connect` + `playFile`)과 동시에 시작합니다. ytdec은 첫 시계 신호 전까지 첫 장면을 띄우고 기다리도록 이미 만들어져 있습니다. 오디오 시작에 실패하면 함께 종료합니다.
  - NAS 프록시 측정(미리 조회한 정보가 있는 상태, 정보를 읽은 뒤부터 재생 가능까지, 영상 2개 × 3회 평균): 8 Mbps·80 ms에서 1.86초 → 1.79초, 2.92초 → 2.26초. 4 Mbps·150 ms에서 3.38초 → 2.98초, 5.65초 → 4.93초.
- **Node.js 22(`jap-node22`)가 있으면 사용**(필수 아님)
  - 썸네일 변환(`thumb.js`)을 Node.js 22로 실행합니다. NAS 측정에서 1장 약 420 → 315 ms였습니다. Node.js 22가 시작되지 않으면 그 썸네일은 Node 8로 다시 만들고, 재생 서비스가 다시 시작될 때까지 Node 8만 씁니다.
  - 수신기 작업에 `--node`를 넘깁니다. `ytfetch.py`는 visionos와 기본 조회를 Node.js 없이 먼저 하고, 둘 다 실패하거나 재생 가능한 형식이 없을 때만 Node.js 22로 JS 해독을 한 번 더 시도합니다.
  - 재생 서비스 본체는 차량 Node 8에 남습니다. `/usr/lib/someip.node`가 Node 8용 네이티브 모듈이기 때문입니다.
  - `requires`에는 넣지 않습니다. 0.1.3의 `needs jap-node22 22.23.4 or newer, which no source has`는 Store가 `/var/opt/jap-node22/current/component.json`에서 22.23.4 이상을 찾지 못했고, 차량의 어느 소스에도 Node.js 22가 없을 때 나는 오류입니다. 이 저장소 트리에는 137 MB 실행 파일을 넣을 수 없습니다(GitHub 100 MB 한도).
  - 상태 확인의 `node` 줄에 썸네일을 Node.js 22로 만들 때 `, Node.js 22 the thumbnails`가 붙습니다.
- 시험
  - `test_ytd.js`: 4초 시작과 오디오보다 먼저 뜨는 디코더, 오디오 실패 시 디코더 종료, 시청 기록 보관·미리 받기·실패 처리, Node.js 22 선택·`--node`·시작 실패 시 Node 8 대체.
  - `test_ytfetch.py`: 마지막 조회 순서, 오디오 연결 보류(설정될 때까지 / 최대 시간 / 남은 범위 없음 / 오류).
  - `test_stream.py`: WebM 첫 범위 분할, `vstart` 시점.
  - 기존 시험의 가짜 수신기 타임라인은 6초 시작 기준이라, 해당 시험 데몬에 `startVideoMs: 6000`을 지정했습니다.

# MyTube 0.1.21

- **주차 중 배터리 보호를 전압 기준으로 바꿈**: 충전 상태(%, 기본 65 %) 대신 12 V 배터리 **전압 11.0 V**(설정: 11.0 V / 11.5 V / 안 함) 아래에서 일시정지합니다. 충전 상태 기준은 시동이 걸린 채 정차한 차량에서도 60 %대에서 영상을 멈췄습니다(실차 보고). 설정 키는 `battery_v`로 바뀌었고 이전 `battery` 값은 쓰지 않습니다.
- `volt12.js`: 헤드유닛의 진단 통로(`InternalTasu.sendTasuRequest`/`sendTasuResponse`, 앱 선언에 `_optional`)로 ReadDataByIdentifier(0x22)만 보냅니다. 엔진 제어기 0x12의 `5853`(배터리 센서, mV), `F442`, 변속기 제어기 0x18의 `F442`(G20 320i처럼 엔진 제어기가 거절하는 차종), 차체 제어기 0x40의 `F442` 순서로 찾고, 처음 응답한 곳을 계속 씁니다. 응답 대기 1.5초(응답 지연 `7F 22 78`이면 4초), 세 번 연속 무응답이면 다시 찾고, 아무 곳도 응답하지 않으면 5분 뒤에 다시 찾습니다. 다른 앱의 진단 응답(다른 제어기, 다른 식별자)은 무시합니다. 5~18 V 밖의 값은 버립니다.
- 판정: 주차 중이고 재생 중일 때만 10초마다 읽고, 3번 연속 설정값 아래면 일시정지합니다. 설정값 + 0.3 V 아래에서는 한 번 미리 알립니다(0.5 V 넘게 회복하면 다시 알림). 차량 신호 `CDS.statusBattery2`는 더 이상 구독하지 않습니다.
- 시험: `kit/tools/test_volt12.js`(응답 해석, 응답 지연, 거절한 곳 건너뛰기, BDC로 대체, 세 번 무응답 후 재탐색, 재탐색 간격, 동시 요청, 진단 통로 없음, 요청 실패). 앱 시험은 저전압 한 번으로는 멈추지 않음, 11.2 V 경고, 10.8 V 세 번 연속에서 일시정지, 요청이 모두 0x22인지 확인합니다. 앱 시험의 조회 간격은 `MGU_YT_VOLT_MS`로 줄입니다.
- 재생 서비스는 바뀌지 않았습니다(0.1.15).

# MyTube 0.1.20 · 재생 서비스 0.1.15

- **라이브 방송 재생**: 원작에서 막아 두었던 라이브 방송 재생을 열었습니다. 라이브 타일을 누르면 가장 최근 부분보다 약 60초 앞에서 시작합니다. 재생 화면에는 진행 막대 대신 빨간 **실시간** 표시가 나오고, ±10초·막대·두 번 탭·노브 탐색, 반복, 다운로드는 표시하지 않습니다. 화질을 바꾸면 라이브를 처음 시작할 때처럼 다시 받습니다.
- 재생 서비스(`ytfetch.py` `fetch_live`): 라이브의 HLS 형식을 씁니다. 영상은 MPEG-TS(H.264), 소리는 ID3+ADTS AAC입니다. 재생목록은 gzip으로 한 번만 받고(1시간 분량 약 70 KB), 조각은 주소의 `/sq/N/` 번호를 바꿔 직접 요청합니다. 아직 만들어지지 않은 조각은 googlevideo가 요청을 붙잡아 두므로 재생목록을 반복해서 받지 않습니다. 영상은 기존 스트리밍 창(`video.h264.part`, `index.bin`, RAM, 지나간 부분 구멍 내기)에 그대로 씁니다. ytdec은 바뀌지 않았습니다.
- 차량 플레이어(`playFile`)는 완성된 파일만 재생하므로, 소리는 `audio.live.<n>.m4a` 파일을 이어 갑니다. 각 파일은 0초부터 받은 곳까지이고, 재생 위치 8초 전보다 앞은 무음 AAC 프레임이라 플레이어 시간이 방송 시간과 같습니다. 재생이 파일 끝 12초 전에 오면 새 파일을 만들고(`audio_live`), `ytd.js`는 머리 파일에서 전체 파일로 갈아타던 방식(`playFile` 후 시계 위치로 `setTime`)으로 넘어갑니다. 새 파일이 늦으면 그 자리에서 버퍼링으로 기다립니다.
- 빠진 조각은 건너뛰고(소리는 그 자리를 무음으로 채움), 타임스탬프가 3초 넘게 튀면 앞 조각에 이어 붙입니다. 403이 나면 다시 조회합니다. 방송이 끝나면 마지막 파일(`final`)과 영상 끝(`video.h264`)을 알린 뒤 끝냅니다. 수신기가 재생 중에 멈추면 라이브를 최근 부분부터 다시 시작합니다(10분에 3번까지).
- 서비스 명령·이벤트: `play {live}`(타일이 라이브: 이어보기 위치 조회 안 함), `state {live: true}`, 라이브의 `time`은 `total: 0`이고, 라이브에서 `seek`는 무시합니다. 라이브는 위치·시청 기록·SponsorBlock을 남기지 않습니다. 예정된 방송(`is_upcoming`)과 처리 중인 방송(`post_live`)은 이유를 알리고 다시 시도하지 않습니다.
- 시험: `native/driveview-d/test/test_live.py`(조각 해석, SPS 크기, 소리 시간축과 MP4, 로컬 googlevideo 대역으로 파일 이어 가기·403·빠진 조각·방송 끝·보관 범위 이탈), `test_ytd.js` 라이브 6건, 앱 시험의 라이브 타일·재생 화면. 2026-12-08 실제 YTN 라이브에서 150초 동안 받아, 소리 파일이 정상 MP4이며 겹치는 구간의 소리가 같고 영상 6,420프레임이 빈틈없이 디코딩되는 것을 확인했습니다.

# MyTube 0.1.19 · 재생 서비스 0.1.14

- **지도는 휴대폰이 보낸 그대로**: 0.1.17~0.1.18의 지도 방향(진행 방향 회전), 지도 글자 다시 그리기, 지도 칸 채우기, 나침반, 지도 축척 설정을 모두 제거했습니다. 차량에서 글자가 뭉개지고 지도 일부가 비어 보였기 때문입니다. 지도 칸은 0.1.16처럼 휴대폰 지도를 비율 그대로 칸 너비에 맞춰 표시합니다.
- 지도 수신기(`mytube-map`)를 0.1.10~0.1.16 바이너리로 되돌렸습니다(sha256 `568d5c19…`). `native/ytdec/map/turn.h`·`motion.h`·`labels.h`·`marker.h`·`view.h`와 해당 시험도 제거했습니다.
- 앱의 `heading.js`, 차량 위치 신호 선언(app.json `signalsFit`, `kit/tools/build.py` `fit_signals`)을 제거했습니다. 재생 서비스 0.1.14는 `map_view` 명령을 더 이상 받지 않습니다(`unknown cmd map_view`는 앱이 무시합니다).
- 지도 칸 위에 늘 떠 있던 길 안내 1단계 안내 줄("카플레이 길 안내가 아직 연결되지 않음"과 조사 결과)을 지도에서 뺐습니다. 조사 결과는 QR 로그 첫 장과 앱 기록에만 남습니다. 실제 안내 데이터가 오면(2단계) 카드를 그립니다.
- **앱 목록 아이콘**: 아이콘(`apps/mytube/icon.png`)의 육각형 바깥 사각형이 불투명한 남색이라, iDrive가 앱 목록에서 아이콘 뒤에 그리는 파란 바탕을 가렸습니다. 육각형 바깥을 투명하게 바꿨습니다.
- 휴대폰 테더링 자동 재연결과 영어(미국)·한국어 2개 언어 구성은 0.1.18 그대로입니다.

# MyTube 0.1.18 · 재생 서비스 0.1.13

- **진행 방향 지도가 지도 칸 전체를 채움**: 진행 방향일 때 지도 수신기가 지도 칸과 같은 크기(예: 960×720)의 프레임을 만듭니다. 카카오내비의 차량 표시(`native/ytdec/map/marker.h`)를 중심으로 돌리고, 차량을 칸 아래쪽(64%)에 둡니다. 휴대폰 지도가 칸을 다 덮지 못하면 최대 1.4배까지 더 확대합니다(`view.h` `fit_zoom`). 원형 지도는 이전 서비스에서만 씁니다.
- **지도 글자를 똑바로**: 지명·도로명 글자를 찾아 지도에서 지운 뒤(`labels.h`), 돌린 지도 위에 글자를 똑바로 세워 다시 그립니다. 이 작업은 지도 그림이 바뀔 때 초당 최대 3번 하고, 그 사이에는 만들어 둔 그림을 돌리기만 합니다.
- 길 안내 카드는 채운 지도 위에 겹쳐 그리고, 칸의 오른쪽 위에 북쪽을 가리키는 나침반을 그립니다. 진행 방향을 아직 모를 때도 북쪽이 위인 채로 차량을 중심에 두고 칸을 채웁니다. 휴대폰이 이미 진행 방향 버드뷰를 보내면 돌리지 않고 양옆을 잘라 칸을 채웁니다.
- 설정에 **지도 축척(진행 방향): 넓게 / 보통 / 가깝게**를 추가했습니다. 앱은 `map_view`에 지도 칸 크기와 확대 비율(`w`, `h`, `zoom`)을 함께 보냅니다. 수신기 상태 줄에는 `fill= car= lbl=`가 붙습니다.
- **휴대폰 테더링 자동 재연결**: 인터넷이 끊긴 채로 마이튜브가 화면에 있으면, 재생 서비스(`uplink.js`)가 마지막으로 인터넷에 연결했던 Wi-Fi(MGU Store에 저장된 휴대폰 핫스팟)에 다시 연결을 요청합니다. 요청은 `mgu-uplink` `ctl.sock` `wifi-connect`로 보내고, 곧바로 한 번, 이후 20초, 1·2·5분 뒤, 그다음부터 10분 간격입니다. 앱은 인터넷이 끊기면 안내 띠와 **연결** 버튼을 표시합니다. 설정 **인터넷이 끊기면 휴대폰 핫스팟에 자동으로 다시 연결**(기본 켬)을 추가했습니다. 네트워크 이름은 로그에 남기지 않습니다.
- **표시 언어를 영어(미국)·한국어로 축소**: 나머지 7개 언어(de, es, fr, it, nl, pt, ru, zh-CN)의 번역, 중국어 화면 글꼴, 키릴 글꼴을 제거했습니다. 이전 설정값(자동 등)은 한국어로 바뀝니다(자동이었고 차량 언어가 영어면 영어). 휴대폰 리모컨 페이지도 영어·한국어만 지원합니다. 키릴 문자 영상 제목은 글자가 빠져 보입니다.
- 재생 서비스 0.1.13: `uplink`·`uplink_connect` 명령과 `uplink` 이벤트를 추가했습니다. 이전 서비스의 `unknown cmd uplink` 응답은 앱이 무시합니다.

# MyTube 0.1.17 · 재생 서비스 0.1.12

- **지도 방향**: 설정의 지도 위 길 안내 카드 바로 아래에 **지도 방향(진행 방향 / 휴대폰이 보낸 그대로)**을 추가했습니다(기본값 진행 방향). 진행 방향이면 카카오내비가 안내 중 보내는 북쪽 고정 지도를 차의 진행 방향이 위로 오도록 돌려, 지도 칸 바깥쪽에 원형으로 표시합니다. 테두리에 북쪽(N)을 표시하고, 길 안내 카드는 원 옆으로 옮깁니다.
- 진행 방향은 BMW 내비의 도로 매칭 위치(`de.bmw.infotainment.navigation.positioning.Positioning` `currentLocation`)로 앱(`heading.js`)이 계산합니다. 위치 좌표는 저장하거나 보내지 않으며, 재생 서비스에는 `map_view {up, deg, kmh}`(방향과 속도)만 보냅니다. 위치 신호는 차량에서 빌드할 때 차량의 신호 목록에 있을 때만 선언합니다(`kit/tools/build.py` `fit_signals`, app.json `signalsFit`).
- 지도 수신기(`mytube-map`)가 지도를 1088×480 원본 크기로 디코딩해, 가운데 원을 진행 방향만큼 돌린 480×480 프레임을 씁니다(`native/ytdec/map/turn.h`). 방향이 바뀌면 약 0.5초에 걸쳐 돌아갑니다.
- 길 안내를 끄면 카카오내비가 보내는 진행 방향 버드뷰는 다시 돌리지 않습니다. 수신기는 시속 20 km 이상으로 곧게 달릴 때 지도가 흐르는 방향을 진행 방향과 비교해(`native/ytdec/map/motion.h`), 화면 아래로 흐르면 원래 그림 그대로 보여 줍니다. 상태 줄과 QR 로그 첫 장에 `up=heading deg= pic=north|ahead told=`가 남습니다.
- 재생 서비스 0.1.12: `map_view` 명령으로 `/run/driveview-d/map-view` 한 줄을 씁니다. 이전 서비스의 `unknown cmd map_view` 응답은 앱이 무시합니다.

# MyTube 0.1.16 · 재생 서비스 0.1.11

- **지도 위 길 안내 카드(1단계)**: 설정의 화면 분할 바로 아래에 **지도 위 길 안내 카드**를 추가했습니다(기본 켬, 화면 분할이 켜져 있을 때만 선택 가능). 지도 칸 위쪽 띠에 회전 화살표·남은 거리·진입 도로를, 아래쪽 띠에 그다음 회전·차선·목적지까지 남은 거리와 시간을 그립니다. BMW 계기판 회전 상자는 쓰지 않고, 휴대폰 내비가 CarPlay로 보내는 iAP2 길 안내 메시지(0x5201·0x5202·0x5204)를 마이튜브가 해석해 직접 그립니다.
- 재생 서비스에 길 안내 메시지 해석기와 수신기(`rg.js`, UDP `127.0.0.1:42160`, 화면 분할이 켜져 있을 때만)를 추가했습니다. 해석 결과는 `/run/driveview-d/guide`(JSON 한 줄)로 앱에 전달됩니다.
- **차량 조사(읽기 전용)**: 화면 분할이 켜져 있으면 CarPlay 프로세스가 시작될 때마다 한 번, 그 프로세스가 불러온 Cinemo 라이브러리의 iAP2 심볼(`NmeIAP2Message::Decode` 등)이 어디에 정의되고 어디서 쓰이는지, `carplay.service`의 실행 계정·미리 불러오는 라이브러리·네트워크 제한을 확인합니다. 결과 한 줄을 지도 칸 카드 자리와 QR 로그 첫 장(`route guidance … probe=`)에, 자세한 목록을 QR 로그 본문(`rg …`)에 남깁니다. CarPlay와 차량 설정은 바꾸지 않습니다.
- CarPlay 안에서 메시지를 복사해 수신기로 보내는 `native/rgtap`의 소스와 호스트 시험을 추가했습니다. 이번 배포에는 포함하지 않으며, 차량 조사 결과를 확인한 뒤 2단계에서 연결합니다.
- 키트: 설정의 `enabledWhen`이 선택형 설정(값이 `off`가 아니면 켜짐)도 조건으로 받습니다.

# MyTube 0.1.15 · 재생 서비스 0.1.10

- 지도 칸 진단 줄에 `CP` 항목을 추가했습니다. Maps on cluster의 CarPlay 패치가 **지금 실행 중인 CarPlay에 실제로 적용됐는지**를 재생 서비스가 직접 확인합니다(Maps on cluster의 패치 기록 `inmem-carplay.json`, 이번 부팅의 패치 결과 `/run/woc-preload/carplay.result`와 실행 중인 `carplay` 프로세스 대조). 값은 `on`, `restart`, `failed`, `noplan`, `off-user`·`off-recovery`·`off-refused`, `file`, `none`, `nocarplay`입니다.
- 휴대폰이 지도를 보내지 않을 때, 패치 상태로 원인이 설명되면 지도 칸 문구를 그에 맞게 바꿉니다. 예: "카플레이 패치가 아직 적용되지 않음 / 지도 계기판 표시 앱에서 헤드 유닛을 재시작하세요". 같은 값이 QR 로그 첫 장의 지도 줄(`cp=`)에도 남습니다.
- 계기판 코딩 7(`KI 7`) 차량에서는 이 패치가 적용된 CarPlay만 계기판 지도 스트림을 보냅니다. 0.1.14 실차 진단에서 Maps on cluster와 마이튜브가 모두 패킷 0개였던 원인을 차량 화면에서 바로 가려내기 위한 변경입니다.

# MyTube 0.1.14 · 재생 서비스 0.1.9

- 지도 수신기가 AVB 스트림에 연결된 뒤 패킷을 하나도 받지 못하면 연결을 새로 만듭니다(20초 후, 이후 40·80·160초 간격). 스트림 송신 측보다 먼저 만든 수신기가 스트림을 보지 못하는 경우에 대비합니다.
- 지도 칸이 비어 있을 때 진단 줄을 한 줄 더 표시합니다. `KI`는 계기판 코딩(`KI_KOMBI_VARIANT`, 9·10은 순정 CarPlay 계기판 지도, 7은 Maps on cluster 패치 필요), `WOC`는 Maps on cluster 서비스(waze-on-cluster)의 AVB 연결 상태와 받은 패킷 수, `MyTube`는 마이튜브 수신기가 받은 패킷 수, `rejoin`은 다시 연결한 횟수입니다. 같은 내용이 앱 로그와 QR 로그 첫 장에도 남습니다.

# MyTube 0.1.13 · 재생 서비스 0.1.8

- 지도 수신기가 지도 스트림 연결에 실패해도 종료하지 않고 1초마다 다시 연결합니다. 이전에는 종료 후 12초 뒤에 재시작했습니다. CarPlay는 연결 직후에만 지도 시작 신호(SPS·PPS·키프레임)를 보내므로, 그 사이에 수신기가 꺼져 있으면 다음 재연결까지 지도가 나오지 않았습니다.
- 지도 수신기를 유튜브 디코더와 같은 root 권한으로 실행합니다. 실차에서 확인되지 않은 `nobody` 계정의 AVB 연결 권한에 기대지 않습니다. 지도 프레임 파일은 계속 `nobody` 소유로 렌더러에 넘깁니다.
- 지도 칸이 비어 있을 때 이유를 표시합니다. **지도에 연결 중**, **휴대폰이 카플레이 지도를 보내지 않음**(계기판 지도 신호가 없음), **지도 시작 신호를 놓침**(CarPlay를 끊었다가 다시 연결) 등입니다. 같은 상태가 QR 로그 첫 장에도 기록됩니다.
- 수신기의 상태 판정을 실차 캡처 패킷으로 시험하는 호스트 테스트(`native/ytdec/test/map_receiver_test.sh`)를 추가했습니다.

# MyTube 0.1.12 · 재생 서비스 0.1.7

- 설정의 QR 로그 첫 장에 화면 분할 설정, 지도 수신 서비스 상태, 지도 프레임 파일 유무를 표시합니다. 수신기가 실행 중이면 시작 이후 받은 패킷과 프레임 수, H.264 초기화 정보와 키프레임 수신 여부도 확인할 수 있습니다.

# MyTube 0.1.12 · 재생 서비스 0.1.6

- 주행 중 동영상이 꺼져 있을 때 화면 분할 옆에 나오던 활성화 권유 문구를 제거했습니다. 주행 시에는 기존 팟캐스트 화면에서 소리가 계속 재생됩니다.
- 화면 분할의 중국어 지도 표시에 빠져 있던 글자 한 개를 보완했습니다.

# MyTube 0.1.11 · 재생 서비스 0.1.6

- 설정 목록 맨 위에 **주행 중 동영상**, 그 바로 아래에 **화면 분할**을 배치했습니다. 동승자 시청에 동의하면 좌우 배치를 선택할 수 있습니다.
- 주행 중 동영상을 끄면 분할 화면과 지도 수신이 종료됩니다. 다시 동의하면 마지막 배치가 복원됩니다.

# MyTube 0.1.10 · 재생 서비스 0.1.6

- 중앙 디스플레이 재생 화면에서 **설정 → 화면 분할**로 지도와 영상의 좌우 위치를 고를 수 있습니다.
- 차량이 제공하는 CarPlay 보조 지도 신호를 별도로 수신합니다. 지도는 읽기 전용이며, 기본값인 분할 끔에서는 지도 수신기가 실행되지 않습니다.
- 기존 동승자 영상 설정을 분할 화면에도 적용합니다. 지도 첫 프레임을 기다리거나 신호가 끊긴 동안 화면에 대기 문구를 표시합니다.

# MyTube 0.1.9 · 재생 서비스 0.1.5

- 저장소를 여러 앱을 담는 **BMW Apps**(`my-little-garret/bmwapps`)로 바꿨습니다. 마이튜브 앱 폴더를 `apps/driveview`에서 `apps/mytube`로 옮겼고, 앞으로 만들 앱의 자리로 `apps/id8cluster`(계기판)와 `apps/hud`(헤드업 디스플레이)를 만들었습니다. 두 앱은 아직 코드가 없어 Store에 표시되지 않습니다.
- 차량에 설치되는 앱 ID(`driveview`)와 재생 서비스 ID(`driveview-d`)는 그대로입니다. 기존 설치는 그대로 업데이트되고 설정과 로그인도 유지됩니다.
- 빌드 스크립트(`kit/tools/build.py`)가 앱 ID와 이름이 다른 폴더도 찾습니다(`app.json`의 `id`로 찾음).
- 재생 서비스가 연결되지 않을 때 안내하는 설치 소스를 `my-little-garret/bmwapps`로 바꿨습니다.
- GitHub 저장소 이름을 `my-little-garret/bmwapps`로 바꿨습니다. 이전 주소로 등록한 차량은 GitHub 로그인을 하지 않았다면 그대로 업데이트됩니다. MGU Store에 GitHub 로그인을 했다면 이전 소스를 지우고 새 주소를 추가해야 합니다(README 안내).
- 재생 서비스는 바뀌지 않았습니다(0.1.5 그대로).

# MyTube 0.1.8 · 재생 서비스 0.1.5

- 설정 화면의 한국어 문구를 이해하기 쉽게 바꿨습니다. **SponsorBlock**은 **영상 속 광고(YouTube 광고 아님)**로 표시합니다(예: "영상 속 광고(YouTube 광고 아님): 협찬"). 재생 중 건너뛰기 버튼의 "스폰서"는 "협찬 광고"로 바꿨습니다.
- **yt-dlp 자동 업데이트**는 **미디어 소스 연결 도구 자동 업데이트**로 표시합니다. 끌 때의 설명도 "재생 서비스에 들어 있는 버전 사용"으로 고쳤습니다.
- 데이터 출처 표기(CC BY-NC-SA 4.0)는 라이선스 조건에 따라 "SponsorBlock (sponsor.ajay.app)" 이름을 그대로 둡니다. 상태 확인 화면의 `ytdlp` 항목과 다른 언어 문구는 바뀌지 않았습니다.
- 재생 서비스는 바뀌지 않았습니다(0.1.5 그대로).

# MyTube 0.1.7 · 재생 서비스 0.1.5

- **볼륨을 만지지 않았는데 화면 위에 볼륨 표시(증가·감소 화살표)가 반복해서 뜨던 문제를 고쳤습니다.** 지금까지는 차량 오디오 관리자가 보내는 볼륨 신호 네 가지 중 어느 것이 와도 표시했습니다. 그중 원시 출력 볼륨(`volumeChanged`)과 알림 91은 차량이 실제로 내보내는 음량이라, 속도 연동 볼륨이나 안내음이 나올 때의 일시적 감쇠처럼 차량이 스스로 바꿀 때도 신호가 옵니다.
- 이제 운전자가 설정한 볼륨(사운드 속성 44, 알림 1)이 실제로 바뀔 때만 표시합니다. 원시 볼륨이나 알림 91이 오면 설정 볼륨을 다시 읽어 보고, 값이 그대로면 표시하지 않습니다. 같은 값이 다시 와도 표시하지 않습니다. 음소거·해제는 그대로 표시합니다.
- 차량에서 보고된 증상: 볼륨을 만지지 않았는데 **증가 화살표와 45, 감소 화살표와 30이 불규칙하게 번갈아** 나타났습니다. 설정 볼륨(45)과 차량이 실제로 내보내는 음량(30)이 번갈아 와서 생긴 표시입니다. 이 상황을 그대로 넣은 테스트를 추가했습니다.
- 설정 볼륨을 읽을 수 없는 차량에서는 이전 방식으로 동작합니다. 다만 설정 볼륨 알림(알림 1)이 한 번이라도 오면 그 뒤로는 실제 출력 음량 신호만으로는 표시하지 않습니다.
- 로그에 표시한 신호와 표시하지 않은 신호를 출처(`raw`, `nt91`, `nt1`, `msp44`)와 함께 남깁니다(각각 최대 40줄). 설정 → QR 로그로 확인할 수 있습니다.
- 재생 서비스는 바뀌지 않았습니다(0.1.5 그대로).

# MyTube 0.1.6 · 재생 서비스 0.1.5

- **설정 → QR 로그**를 추가했습니다. 최근 로그를 압축해 QR 코드 여러 장(최대 8장)으로 화면에 보여 줍니다. 휴대폰으로 모든 페이지를 찍어 보내면 `tools/qrlog_decode.py`가 원래 로그로 되돌립니다. SSH나 로그 수신 서버가 없어도 차량 로그를 꺼낼 수 있습니다.
- 로그에는 재생 서비스 로그(오디오 연결 기록 포함), 영상 디코더 로그, 앱 로그가 시간순으로 합쳐지고, 끝에 상태 확인 결과가 붙습니다. 계정 정보, 영상 ID·제목, 이메일, 공인 IP, 차대번호는 기존 로그 보내기와 같은 방식으로 가립니다. 로그는 차량 밖으로 전송되지 않습니다.
- 코드 크기는 크게/보통/작게 보기 중에서 고를 수 있습니다. 1페이지에 가장 최근 기록이 들어갑니다.
- 재생 서비스가 0.1.5보다 오래됐거나 연결되지 않으면 앱 로그만 표시합니다.
- QR 인코더(`kit/runtime/qrcode.js`), QR 로그 화면(`kit/runtime/qrlog.js`), 해독 도구는 `akakingj/myapp-id7`의 MIT 키트에서 가져왔고, 같은 형식(`MGULOG2`)을 씁니다.

# MyTube 0.1.5 · 재생 서비스 0.1.4

- 왼쪽 메뉴 맨 아래에 **설정** 버튼을 추가했습니다. 누르면 설정 목록이 화면 위에 바로 열립니다. 이전에는 검색 → 메뉴 → iDrive 메뉴 끝까지 내려가야 했습니다.
- 설정 목록의 첫 줄을 **주행 중 동영상**으로 옮겼습니다. 켜면 설정 목록이 닫히고 동승자용 주의 문구가 나오며, **동의합니다**를 눌러야 적용됩니다. 기존처럼 주차한 상태에서 켜야 주행 중에 영상이 나옵니다.
- 앱이 직접 화면을 그릴 수 없는 환경(GPU 렌더러 없음)에서는 설정 버튼이 기존 iDrive 메뉴를 엽니다.
- 재생 서비스가 차량 오디오 연결 목록이 바뀔 때마다 로그에 한 줄씩 남깁니다(`audio connections: …`). 재생 중 내비게이션 안내 음성이 들리지 않는 문제를 차량에서 확인하기 위한 진단입니다. 볼륨은 바꾸지 않습니다.
- 재생 서비스 테스트 중 가짜 조회 파일을 쓰는 도중 읽어 Node 8에서 간헐적으로 실패하던 검사를 고쳤습니다.

# MyTube 0.1.4 · 재생 서비스 0.1.3

차량에 별도 Node.js 22(`jap-node22`)를 설치하지 않아도 됩니다. 0.1.3 설치 시 Store에 표시되던 `needs jap-node22 22.23.4 or newer, which no source has` 오류를 해결했습니다.

- 썸네일·댓글 프로필 이미지 변환(`thumb.js`)을 차량 펌웨어에 내장된 Node 8에서 실행합니다. 재생 서비스가 원래 사용하던 런타임입니다. NAS 측정에서 변환 프로세스 1개의 최대 메모리가 약 70 MB(최신 Node)에서 약 41 MB(Node 8)로 줄었습니다.
- yt-dlp를 JS 런타임 없이 실행합니다. 기본 조회(visionos)는 원래 JS 해독이 필요 없고, 예비 조회도 시험 영상 6개에서 Node.js를 쓸 때와 같은 형식을 얻었습니다. 예비 조회 시간은 3.8~4.0초에서 1.6~1.8초로 줄었습니다.
- 재생 서비스의 `requires`에서 `jap-node22`를 뺐습니다. 상태 확인의 `node22` 항목과 Node.js 22 설치 안내도 없앴습니다.
- 설치 검사(`check.sh`)는 차량 내장 Node(`/usr/bin/node`)로 JPEG 디코더를 불러옵니다.
- Node 8 문법 검사 대상에 `thumb.js`와 JPEG 디코더를 넣었습니다. 일부 테스트가 Node 8에 없는 함수(`fs.rmSync`, `assert.match`, `mkdirSync` 재귀 옵션)를 써서 실패하던 문제도 고쳤습니다.

# MyTube 0.1.3 · 재생 서비스 0.1.2

영상을 누른 뒤 재생이 시작되기까지의 대기 시간을 줄였습니다.

- 영상을 누르면 스트림 조회(yt-dlp)를 바로 시작합니다. 이전 영상 정지와 시청 기록의 이어보기 위치 확인(최대 2.5초)이 끝나기를 기다리지 않습니다.
- 재생에 쓰지 않는 HLS·DASH 매니페스트를 조회하지 않습니다. 스트림 조회 요청이 3회에서 2회로 줄었습니다.
- 첫 오디오 구간을 1 MB 단위가 다 받아질 때까지 기다리지 않고, 재생에 필요한 길이(최소 30초, 남은 오디오를 받는 예상 시간의 1.5배)가 되면 바로 준비합니다. 기존 최소 길이는 60초였습니다.
- 앱이 서비스에 연결되면 다음 5초 주기를 기다리지 않고 yt-dlp를 미리 불러 둡니다.
- 미리 조회한 정보로 재생한 영상도 탐색(seek) 때 그 정보를 다시 사용합니다.
- 대역폭과 지연을 제한한 프록시에서 동일 영상의 재생 준비 시간을 비교했습니다. 8 Mbps·80 ms에서 5.8~6.4초 → 3.8~5.6초, 4 Mbps·150 ms에서 약 8.9~9.1초 → 6.2~8.0초입니다. 시청 기록 확인 시간과 차량 오디오 연결·디코더 시작 시간은 이 값에 포함되지 않았습니다.

# MyTube 0.1.2

- AIWorks Web의 EVA 테마에서 가져온 검보라 바탕, 연두색 포커스, 주황색 경고와 사선 패널을 적용했습니다.
- 홈, 재생, QR 로그인, 서비스 설치 안내와 차량 앱 아이콘을 같은 색으로 정리했습니다.

# MyTube 0.1.1

- 메뉴, 썸네일 포커스, 재생 막대를 짙은 회색과 붉은 색으로 다듬었습니다.
- 차량에 있는 Node.js 22, Python 3.12, GPU 렌더러와 iDrive 컨트롤러 연결 도구를 재사용합니다.
- 재생 서비스에서 사전 컴파일된 yt-dlp의 중복 파일을 줄였습니다.
- 앱에 재생 서비스가 연결되지 않거나 진단에서 설치 문제가 발견되면 필요한 도구와 스토어 소스를 안내합니다.
- 차량 등록 주소를 `my-little-garret/mytube`로 옮겼습니다.

# MyTube 0.1.0 (2026-12-03)

- RideTube 기반 MyTube 첫 시험판입니다. 아이콘과 화면 색상, 탐색 항목과 타일의 포커스 표시를 변경했습니다.
- 한국어와 480p를 초기 설정으로 지정했습니다.
- 첫 재생의 오디오 수신과 영상 인덱스 요청을 병행하고, 각 준비 단계의 시간을 차량에 기록합니다.
- MGU Store에서 `main` 브랜치를 등록해 앱을 차량 내에서 빌드하고 `driveview-d` 서비스도 함께 설치할 수 있습니다.

## RideTube 원본 변경 이력

## Next release (app)

- **Fix: Korean titles and labels blank on the car** (the menus in the car's own list were Korean, the app's screens showed no Hangul at all; Latin text and numbers still drew). mgu-render keeps every app's glyph atlases in one shared texture of two 1024 x 4096 columns, and an atlas goes there whole: the Korean atlas (1024 x 2976) found no room once other atlases took more than 1120 rows of a column. A tall atlas now goes to the GPU in pieces of at most 512 rows (`fonts.piece`), each its own atlas, and `record.js` sends one glyph run per piece. The software path and measuring keep the whole atlas; short atlases are unchanged. (The same fix as the Korean edition of Spotify and appsKOR's kit.)
- Tests: `test_runtime` (Korean text recorded in pieces of at most 512 rows, never the whole atlas, drawing the same pixels).
- Only atlases taller than 2048 rows are split, so the Latin and Cyrillic atlases (1729 rows at most) still reach the GPU whole.
- The volume pill follows the car's 0 to 100 volume of the main cabin output, and other outputs no longer move it. Thanks to @robertnisipeanu (#27).

## Next release (service)

- After a pause, playing again could stay silent until you pressed play a second time. The car had kept RideTube's sound on a connection of its own that played nothing. The service now closes that connection and opens a new one. Seen in a log report from a car in Romania.
- The first time shown for a new video no longer waits when the previous video ended a moment before.

## App 0.7.0 and service 0.5.9

Comments and Gemini's Ask in the player, laid out as in YouTube's TV apps.

- Two new buttons in the player's top bar, Comments and Ask. Each opens its own pane on the right of the screen; press the button again to close it. The video gets narrower and stays playing. Turn the knob on the pane or drag it with a finger to scroll.
- Comments shows the video's comment count and its top 40 comments, one card each: the author's profile picture, their name, how long ago, the text, likes and replies. Two pills at the top switch between Top and Newest.
- Tap a comment that has replies (the blue "replies" line) to read its first 20 replies under it. Tap it again to close them.
- Ask is YouTube's own Gemini, the Ask button of YouTube's TV apps, on the YouTube account RideTube is signed in to, with nothing to set up. It shows YouTube's suggested questions for the video (Summarize the video, Recommend related content, questions about this video), in the app's language. Tap one: the answer comes under it with follow-up questions. A moment of the video in an answer has its time in pink: tap it to go there. A suggested video shows as a card with its thumbnail, channel, views and age, and plays when tapped. YouTube sends no duration for these. There is no voice or typed question.
- A video with no chapters of its own gets Ask's moments as chapters, when RideTube is signed in. After 30 seconds of playback the service asks YouTube once for the summary's moments. They show as marks on the progress bar, and the one playing shows beside the time, like real chapters. It is free and never uses your own Gemini key.
- Without an account, or where YouTube does not offer Ask, your own Gemini API key can summarize the video instead (free at aistudio.google.com/apikey): turn on the Phone remote, open its page on your phone and paste the key into the box. The car keeps it (only the service can read it) and sends it to Google only. Nothing is asked until you tap Summarize the video. Remove key in the pane deletes it from the car.
- The pane only shows while the picture shows. In podcast mode (driving) it is hidden.
- With the pane open, Repeat is only in the menu, to leave room for the other controls.
- In the player, the touchpad's pointer now shows over the video, and two fingers on the touchpad scroll the Comments or Ask pane.
- The knob now goes through the player's top bar from left to right: Back, Ask, Comments, Download, On phone. It used to jump from Back to Download, then back to Comments and Ask.
- The app log notes what the touchpad sent, one line every 5 seconds while it is used, so Send logs shows touchpad problems.
- Needs service 0.5.9. With an older service the buttons don't show.
- Fixed in the service: the Library could show a download as ready a moment before it finished, still under the title it had when you asked for it.
- The car's cluster and head-up display list the video playing and the next ones from the queue, up to 5. Contributed by @cars-done (PR #25). The head-up display's top line still says "Online source": that is the car's own label for the player, and RideTube can't change it.
- Fixed in the service: a video resumed far into it, then paused and played again before its first second, gave the car only the start of the audio with a jump past its end, and the car refused it (ITEM_UNPLAYABLE). It now waits for the whole audio file, as a seek there does.
- The health check names the yt-dlp the service really uses: after an update the row says "(updated)", not the bundled version.

## App 0.6.7 and service 0.5.8

Repeat for a music video on repeat, and RideTube in Korean.

- Repeat is in the player's overlay (middle left, beside Close), in the podcast view's header while driving, and in the menu (Repeat on / off). It is also a setting and stays on until you switch it off.
- With Repeat on, the service plays the video again from 0:00 when it reaches the end, instead of ending it. There is no "Preparing", no Up next, and no new YouTube lookup. The audio, already complete on the car, plays again from the start. Of the video, only its first minutes are fetched again, because the car keeps just a window of it in memory. A downloaded video loops with nothing fetched at all.
- Repeat needs service 0.5.8. With an older service the control doesn't show.
- Fixed in the service: a stop that came while a resumed (or looped) video was restarting the car's player left a wait behind. The next video's first time update then went to that wait, so the video skipped its resume point.
- Translated into all the app's languages.
- RideTube now speaks Korean: menus, settings, the car's own RideTube menu and the phone remote page. Pick 한국어 under Language, or leave it on Auto with iDrive set to Korean. Korean video titles now draw with a Korean font.

## App 0.6.6 and service 0.5.7

Video playback uses less of the car's processor, and when the car's player refuses the sound at the start, the service tries once more.

- The video is no longer scaled up to the screen size before it is drawn. On phone data the stream is 854x480, and each frame used to be enlarged 2.25 times and padded with black bars on its way to the screen. Now the frame keeps the video's own size and the app draws it where the picture was. Measured parked on an 854x480 video, the decoder went from about 18.6 % to 15 % of a core, with no dropped frames.
- After a minute of pause the video decoder closes its session. Before, it woke up hundreds of times a second with nothing to decode, which cost about 4 % of a core for the whole pause. The paused picture stays on screen.
- A RideTube page that isn't changing is redrawn every 100 ms instead of every 16 ms. It goes back to full speed as soon as something moves or you touch the screen.
- Some cars refuse the sound with an "ITEM_UNPLAYABLE" error just after a video starts, before any of it has played. The service now waits 2 seconds and gives the player the same file again. A second refusal, or one later in the video, still shows the error. We don't know the cause yet, so this may not help every time.
- "Send logs" reports now name the audio stream the car got (format, codec, sample rate, channels) and the size of each file handed to the player, to help find that cause.

## App 0.6.4 and service 0.5.4

Resuming a video now picks up where you last stopped, even if that was on another device.

- A video starts at the later of two points: where you left it in the car, and where YouTube has you from your phone, tablet or TV. Before, the car's own position always won, so a video you had watched further on an iPad started again at the older point saved in the car.
- Videos opened from Continue watching carry no YouTube position. When you are signed in, the service now looks the video up in your YouTube history and waits at most 2.5 seconds for it. Signed out, or with no answer in time, the video starts where the car left it.
- A video you finished in the car but are partway through on YouTube resumes at YouTube's point instead of at the start.
- The resume notice is now two buttons. "Resumed at 22:40" keeps playing from there and closes the notice, and "Start over" goes back to the beginning. Before, the whole notice was one button, and pressing it always started over.
- The notice stays 10 seconds instead of 5, which leaves time to choose.

## App 0.6.3

- Video while driving now stays available when the app restarts while the car is moving, for example after an update
  or a head unit restart. Before, the passenger lost the picture until the car had been parked once, which looked as
  if the setting had switched itself off. Switching the setting on while moving still doesn't count until you park,
  and switching it off still works at once. If the setting was already on before this update, the picture is there
  right after it, even while driving.

## App 0.6.1 and service 0.5.3

RideTube can now use the proxy set in the MGU Store, for networks that block YouTube (#21).

- Set the proxy in the MGU Store (Settings → Proxy, or its phone page): `http://host:port` or `socks5://host:port`,
  with `user:password@` if the proxy needs one. RideTube reads the Store's setting and has no proxy address of its own.
- RideTube has a new setting, "Use the MGU Store's proxy". Until you change it, it is on when the Store has a proxy
  and off when it doesn't. After you switch it yourself, your choice stays. Off goes direct and leaves the Store's
  proxy alone.
- The proxy also does the name lookups, so the car's DNS doesn't matter. TLS still runs end to end to YouTube.
- If a proxy is set and can't be used (wrong setting, proxy down, password refused), RideTube fails with an error that
  names the proxy. It does not fall back to a direct connection. Diagnostics shows the proxy in the DNS and TLS rows.
- Log reports leave out the proxy's address, user name and password.
- The HTTP and SOCKS5 tunnels come from @istt1899's fork, and the parser for the setting from the MGU Store
  (mgu-updater's `tunnel.js`).
- Service 0.5.3 also includes the voice assistant pause from 0.5.2 (below), which was never released on its own.

## Service 0.5.2

- A root-only pause for a voice assistant on the car (Majordome) while it listens: SIGWINCH does what the app's
  pause does if a video plays, SIGUSR2 resumes it only if that pause is still the hold's (not after the user's own
  pause, stop or new play). A hold not released within 150 s resumes by itself. The daemon writes its pid to
  /run/jap-ridetube-d/ytd.pid once both listeners are in. The app's ctl socket is not touched.

## Service 0.5.1

Videos now stream while they play instead of being downloaded whole. This builds on @7amoody1985's work in #20.

- The service fetches only the part of the video around where you are watching, up to 2 minutes ahead and at most
  48 MB, and drops what is behind. Before, every play fetched the whole video, so a long video cost its full size in
  mobile data even if you watched five minutes of it.
- A far seek, ahead or back, starts from that point. On a 10 Mbit link, a seek to minute 50 of a 67 minute video had
  not started after 20 minutes; it now plays in about 2 s once the audio is in.
- The video part sits in RAM, in a 256 MB tmpfs of which about 6 to 20 MB is used while playing. With less than
  600 MB of memory free on the head unit it goes to flash instead and works the same way. The audio file stays on
  flash.
- Flash writes per play drop from the whole video (up to about 500 MB) to about twice the audio file.
- VP9 and H.264 both stream. A video with no index to stream from is fetched whole, as before.
- Downloads are still fetched whole. Pressing Download on a video that is playing now downloads it once the play
  stops.
- A far seek made before the audio has finished downloading still waits for the audio, and no longer fetches video
  meanwhile that would only be thrown away.

## App 0.6.0 and service 0.5.0

You can now download videos and watch them with no internet.

App:
- The player has a Download button, left of On phone. It shows the progress while the video downloads and reads
  Downloaded once the video is on the car. To remove a download, press Downloaded, then press again within 5 seconds.
- Library is on the rail (and in the menu). It holds Continue watching and the videos on this car.
- Home has an On this car shelf. Signed out, Home now shows Continue watching and On this car, with a Sign in tile.
- A tile that is still downloading says so. If the download stopped, the tile says why (download failed, not enough
  space).
- When a video can't play for lack of internet, the player says that downloaded videos still play, in Library.
- New setting to download the 3, 5 or 10 newest Subscriptions videos on its own. It is off by default.
- What's new page for 0.6.
- The new texts are in all 9 languages.

Service:
- Videos play in VP9 when YouTube has it at the chosen quality, and in H.264 otherwise. Videos that YouTube offers
  only in VP9 used to fail with "YouTube offers this video in no format RideTube can play". They play now. If the
  head unit can't decode VP9, the video is fetched again in H.264 from the same place, and the service sticks to
  H.264 after that, restarts included. Deleting `state/codec.json` in the service's folder turns VP9 back on.
- New commands `library`, `download`, `remove` and `auto_download` (cap `download`).
- One download runs at a time. Starting a video stops the download, and it starts over from scratch afterwards.
- A download starts only with 4 GB free on the head unit. With less, it waits and its tile says not enough space.
  A download that is running stops if free space drops under 1 GB.
- Downloads stay until you remove them. The cleanup after a play, the cache limit and the thumbnail limit skip them.
- A download cut short by a reboot or a failure never counts as on the car. It is fetched again, up to 3 tries.
- A downloaded video plays from its files, with no network and no yt-dlp. Its thumbnail stays on the car as well.
- Auto-downloads run only when signed in and on Wi-Fi, never on the phone's data. They skip Shorts, live videos,
  members-only videos, videos over an hour and videos already watched.
- When a play fails with no network, the error tells the app (`offline`).
- Pausing in the first minute of a video now stops the sound. The car's player could keep playing the first
  minute's audio after a pause, with the clock still moving. The service now sends STOP a second time, and if the
  player still plays, it releases the audio. Resume starts again where you paused.
- The player could show no progress bar at the start of a play. This happened after a pause right at the start
  (the 12 V battery check can cause one), and while a video resumed past its first minute waited for the rest of its
  audio. After such a pause, resume also started at 0 instead of the saved place. All of this is fixed.

## Service 0.4.8

- Resuming after the player stopped mid-video could lose your place. While the audio restarted, the service took the
  new file's first times (from 0 s) as the position, so it saved 0 as the resume point and restarted the picture at 0.
  It now ignores those times until the resume lands.
- Pausing and resuming again while a resume was still starting could jump back to the start of the video. The newer
  resume now takes over.

## App 0.5.1 and service 0.4.7

Fixes found while testing 0.5.0 in the car and in the emulator.

Service:
- Changing the quality could leave the picture frozen while the sound went on. Two causes, both fixed. After a
  restart at a late point, ytdec seeked past the frames it knew about and decoded up to the target without showing
  anything (about 100 s on a 23-minute video). It now starts a new ytdec there, or right after the video it needs
  has arrived. And when the restart had to wait for the full audio, the player ignored the new file and the clock
  stayed where it was; the full audio now plays on a new connection, as a resume does.
- The frame watchdog counts audio played, not wall time. On a slow player the old count stopped videos that were
  fine and left them audio only.
- Saved Mixes ("Mix - ..." in Playlists) open. YouTube has no playlist page for them, so the service reads the Mix
  from its watch page.
- When YouTube asks to sign in to prove you are not a bot, the error says so and suggests another network, such as
  the phone's hotspot. The service no longer retries or updates yt-dlp for it.
- Some music videos are Premium only and point to a free version. RideTube now plays that version.
- "no avc1 video" now reads "YouTube offers this video in no format RideTube can play".

App:
- Where RideTube runs the whole screen, the rail entries spread over the full height of the strip, with no empty
  band above Search.
- Liked videos and Watch later: after the first 15 videos, the app waited only 15 s for the rest and then asked for
  the whole list again. It now waits up to 90 s and asks once. The header says "Loading..." until the rest is there.
- On phone: the QR code keeps the time of the press, so it no longer changes while someone scans it, and the car's
  home and back icons stay on screen.
- Phone remote: the description wraps to two lines (it was cut off in Russian).

## RideTube 0.5: app 0.5.0 and service 0.4.3

The first big update since 0.4. After the update, RideTube opens once on a "What's new" page with the list below
in short.

- What's new: the first time RideTube opens after an update to a new series (0.4 to 0.5, say), a page lists the
  new features, in the app's language, with OK to go on. A first install does not show it, and neither does a
  small update within the series.
- The selected video (by the knob or the touchpad's pointer) is easier to see: a lighter card in a white frame.
- Playlists show all their videos (#17). YouTube's TV answer holds 15 videos a page, and the service only read the
  first one. It now reads the next pages too, up to 1000 videos, for playlists and Watch later. The first 15 show
  at once while the rest load. If a later page fails, the videos already read still show.
- Previous and next on the -10 s and +10 s buttons (#18). In the player and in the podcast view, a tap still
  seeks 10 s. Held for over half a second, the button turns into previous or next, and letting go takes it. This
  works with a finger and with the controller's press. Next plays the next video in the list, then what YouTube
  plays after it. Previous goes back to the start, or to the video before when used in the first 3 seconds.
- Two fingers on the controller's touchpad scroll the page, as on an iPhone: fingers up, the videos go up. RideTube
  turns the touchpad's touch mode on while it shows and off again when it hides, as the HMI's speller does.
- One finger on the touchpad moves a pointer, a round dot. The video under it is selected, and a tap on the
  touchpad or a press of the knob plays it. Turning the knob hides the pointer; it also hides 5 s after the finger stops.
- With Video while driving switched on and its disclaimer agreed to (while parked), typing a search works while
  driving too, from the Search page and the menu. Before that, or with the setting off, it stays parked only.
- A volume display: turning the volume knob (or the wheel's buttons, or muting) shows the level as a bar and a
  number, with an arrow up or down, for 2 seconds. The car's own volume pop-up is hidden behind the video.
- The controller knob goes straight from tile to tile. Before, its first turn put a red frame round the whole page
  and scrolled it to the end before reaching any tile. A finger still drags the page.
- Where the car's own menu bar runs the screen (not the kit), its buttons are still -10 s and +10 s.
- Chinese: three texts no longer show gaps (the two full-width touch notices and the yt-dlp setting). The Chinese
  font was missing 7 of their characters; a test now checks every Chinese text against it.
- With an older service, playlists still stop at their first 15 videos. With an older app, at 100.

## Service 0.4.2 and app 0.4.5

- yt-dlp updates on the car, contributed by Alex Arghir (PR #15). When a YouTube change breaks yt-dlp, a fixed
  yt-dlp release usually comes out within days, and until now the car waited for the next RideTube service. The
  service now looks for the newest yt-dlp release itself: 2 minutes after it starts, then daily, and after a play
  fails past its retries. It checks the download against the release's `SHA2-256SUMS`, repacks and precompiles it
  as `build_pyz.sh` does, imports it once, and then fetches with it. The service's own `ytdlp.pyz` stays the
  fallback. All of it runs as the fetch user, never as root.
- App: the setting "Update yt-dlp by itself", on by default. Off, the service uses only its own yt-dlp. With an
  older service the setting does nothing.
- If an updated yt-dlp file is damaged (a power cut during an update, say) or does not import, the fetcher falls
  back to the service's own yt-dlp, so plays keep working. A release that fails its checks is tried again the next
  day, and a look that hangs is stopped after 15 minutes.
- Service: `ytfetch.py update`, the `ytdlp` command and event.

## What's new since the first release

The first public release was app 0.3.6 with service 0.3.7, on 4 November 2026. This is what came after it, in
short. Each version's own section below has the details.

### Watching

- History and Playlists pages: the videos you watched, Liked videos, and the playlists you made or saved. A video
  played from a grid or a playlist goes on through the rest of it. (0.3.10, 0.4.0)
- Watch next: when a list runs out, the first related video plays after a 5 s countdown. (0.4.0)
- A video you come back to starts where you left it, with Start over for 5 s. (0.4.0)
- Lists hold up to 100 videos. Shorts show only with the new Show Shorts setting, and live streams carry a LIVE
  tag. (0.4.0)
- Close ends a video at once and gives the speakers back to the car. (0.3.9)

### Controls

- Full screen: the car's title bar and left column are gone, so RideTube gets all 1920 × 720 pixels. (0.4.0)
- The steering wheel's next and previous buttons skip videos, and held they seek. Next also skips a SponsorBlock
  segment or goes to the next chapter. (0.3.13, 0.4.0)
- Drag the progress bar to seek, or double tap the left or right third of the video for 10 s back or forward.
  (0.3.13)
- The car's media screen and the cluster show the video's title, channel and picture. (service 0.3.12)

### Languages

- The app can show in French, Dutch, German, Spanish, Italian, Portuguese, Russian or Simplified Chinese (中文),
  from the same package. The Language setting's Auto follows the car. (0.4.0, 0.4.2)
- YouTube's language and country follow the car's iDrive setting. (0.4.1)
- Titles in Cyrillic, Romanian (ș ț) and Vietnamese keep their letters. (0.3.11, 0.3.14)

### Fewer failures

- Playback recovers by itself after a sound dropout, a failed audio start or a download that dies mid-video, and
  quick taps while a video starts no longer lose it. (service 0.4.0)
- Videos play on a head unit whose clock is wrong, with a one-time security warning. (0.4.0)
- Sound on 2021 head unit software (I_21w12, J18_21w42): the service now builds the audio descriptions those cars
  lack. Not confirmed on those cars yet. (service 0.4.0)
- Fixed: videos that would not play (`ITEM_UNPLAYABLE`), the Search menu closing by itself, live videos failing
  only after two retries, and Previous not going back to 0:00. (0.3.8 to 0.3.13)
- The download stops when the head unit has less than 256 MiB free. (0.3.7)
- yt-dlp updates itself on the car (a setting, on by default), so a fix for a YouTube change no longer waits for a
  RideTube release. Contributed by Alex Arghir. (service 0.4.2)

### Help and safety

- Send logs: one button sends a cleaned-up log and shows a code to add to your GitHub issue. Health check runs
  12 checks on the car and shows which one fails. (0.3.12, 0.4.0)
- Video while driving only turns on when you switch it on while parked, and only after you agree to its
  disclaimer. (0.3.7, 0.4.2)
- Only RideTube itself can talk to its service now; before, any app on the head unit could. (service 0.4.0)

Thanks to @marilykinson-glitch, whose fork brought the History and Liked feeds, related videos, the Shorts
handling, the dropout recovery and the command-sequence tests, and to 小白151 (JackieZ123430) for the Chinese
translation.

## App 0.4.4

- YouTube's dark greys: a #0f0f0f background with grey cards. In fill mode the pages use the whole screen: they
  start at the top, and four wider tiles reach the right edge, with a shelf's next arrow over the fourth tile.
- The rail sits at the screen's left edge, over the strip where the car's back arrow usually is, and the tiles get
  wider. That needs both renderers to give the app taps there, which Full-width touch (below) does. RideTube
  reads each renderer's touch area at start; where one keeps that strip for the car (its default today), the
  rail stays right of it, as in 0.4.3, so a tap meant for RideTube never lands on the hidden back arrow and closes
  the app.
- Health check has a width row: whether taps reach the left edge, and if not, that Full-width touch gives the full
  width.
- The player is grey when no video shows, and the phone remote's QR code is bigger.

## Full-width touch 1.4.0 (`mgu-render-id7-touch`, new Store tool)

- Optional, iDrive 7. It gives both renderers (the Store's `mgu-render` and the kit's `idrive7-renderd`) the
  whole screen as the area apps may claim, 0,0,1920,720 instead of 84,0,1836,720. Apps claim only what they
  draw, so the others still leave the back column to the car and keep its back arrow. Leave a full-screen app with
  the BACK or MENU button.
- Install restarts a renderer only when it runs without that area. Removal puts the renderers' settings back; the
  running renderers keep the area until the head unit's next start.
- The same default is proposed to the renderers themselves (robertnisipeanu/mgu-store and
  cauliflowermossgrape/idrive7-apps). Once it ships, the tool can be removed.

## App 0.4.3

- Search page on the rail: Type a search (typing works only while parked), your last 10 searches as tiles that
  run again with one press, a Clear tile, then the results. A Menu tile opens the car's RideTube menu (account,
  settings, logs). The search page idea comes from @marilykinson-glitch's fork.
- Phone remote (needs service 0.4.1): Phone remote in the menu shows a QR code. A passenger on the car's Wi-Fi
  hotspot scans it, then pastes a YouTube link or types a search on the phone. A link plays as if tapped, with the
  same parked rule; a search gets its results ready in RideTube. The phone page shows in the app's language.
- The iDrive controller reaches every tile on every page by turning, keeps its place when the page changes, and
  push left goes back on the logs, disclaimer and clock pages.

## Service 0.4.1

- The phone remote: a small web page served only while the remote is on, on the car's hotspot address, by a
  process under its own user. Each time it is turned on it gets a new 128-bit key, carried in the QR code. The
  phone can only search, play and ask what is playing; it never reaches the account, the feeds or the logs. At
  most one action a second. It turns off after an hour with no phone action, when RideTube closes, and when the
  service stops. One firewall rule opens the port while it is on, and is removed at off, at exit and at start.
- Fixed: no video would start ("lease DNS" error) when the car's network lease gives its DNS server with a
  port, such as `127.0.0.1:5354`. The fetcher now uses that port instead of 53.

## App 0.4.2

- Video while driving now asks first. Switched on, it shows a disclaimer: only for passengers in a car coded for
  video in motion, follow the law where you drive, and RideTube's authors are not responsible for any misuse,
  accident, fine or damage. The setting counts only once you press I agree; Cancel, or leaving the page, turns
  it off again. A car where it was already on keeps it.
- Six more languages for the app's menus, pages and settings: French, Dutch (also for Flemish), German, Spanish,
  Italian and Portuguese. On Auto, RideTube follows the car's iDrive language; the Language setting can also pick
  one. A car in a language RideTube does not have (Swedish, say) keeps the app in English, while YouTube still
  follows the car. The car's own menu for RideTube shows in the same languages. Texts the service sends (health
  check rows, its error messages) stay in English.

## App 0.4.1

- YouTube's language and country now follow the car's iDrive language setting (de_DE: German, Germany;
  en_GB: English, United Kingdom). The country always comes from the car. The language does on Auto; a language
  picked in Language is used as it is. The app's own text stays in English unless the car is set to Russian or
  Chinese. 0.4.0 sent Russia or China as the country for Russian or Chinese, wherever the car was.
- Needs nothing new on the service: 0.4.0 already takes a language and a country.

## App 0.4.0

- Full screen: RideTube now covers the whole screen. The car's title bar and left column are gone, so the rail,
  the tiles and the player get all 1920 × 720 pixels. Touch works as before. The rail sits just right of the
  car's back-arrow strip at the left edge, because a tap there still goes to the car and closes the app. The
  tiles are a little narrower so four still fit in a row.
- Error messages no longer start with "fetch:".
- A wrong head unit clock: while the service skips the certificate date check (see Service 0.4.0), a security
  warning shows once, until you press OK, and the menu's info line starts with "Wrong clock" until the clock is
  set. An older service sends nothing, so nothing shows.
- History: a new page on the rail and in the menu with the videos you watched, as YouTube lists them on your
  account. It needs you signed in, like Subscriptions.
- Health check: a new menu entry that runs the service's checks on the car and shows one row per check, ok or
  failed, with Run again. A result the service reports as unknown shows a grey dash and does not count as a
  failure.
- Watch next: when the list runs out, the first related video plays after the usual 5 s countdown. The related
  list comes from YouTube's own watch-next answer.
- The steering wheel's next picks the first that applies: skip the SponsorBlock segment you are in (one set to show
  a Skip button), the next video in the list, the next chapter, then the first related video. Held, it still seeks.
- A video that starts where you left it says "Resumed at 12:34 · Start over" for 5 s. Start over goes back to the
  start.
- Lists hold up to 100 videos. Feeds used to stop at 20 and a playlist at 50.
- Shorts show only when the new Show Shorts setting is on (it is off by default), and they never count toward a
  list's 100.
- Live streams and upcoming premieres show a red LIVE tag where the length goes. They can't be played yet, so a
  tap says so instead of trying.
- Russian: the app, its menus and its settings can now show in Russian, from the same package as English. A new
  Language setting offers Auto, English, Русский and 中文. Auto follows the car's language and falls back to
  English. Texts the service sends (health check rows, its error messages) stay in English. Russian YouTube feeds
  (Russian titles and shelves) need service 0.4.0; an older service keeps sending the feeds it sent before.
- Simplified Chinese (中文) comes in the same package: the rail, search, account, playback controls, settings,
  History, the health check and the log report. Chinese titles outside the UI font draw from a GB2312 title
  font. The package grows from about 2.5 MB to 3.2 MB.
- These need service 0.4.0. With an older service the new menu entries stay hidden and the app works as before.

## Service 0.4.0

- A wrong head unit clock. A Send logs report showed every video failing with a TLS error. The head unit's clock
  was 5 weeks behind, so YouTube's certificate looked not yet valid. When the clock reads a date before this
  release's day (`BUILT` in `ytd.js`), the clock is wrong for sure, and the service now skips one TLS check: the
  certificate's validity dates (OpenSSL's `X509_V_FLAG_NO_CHECK_TIME`). The certificate must still chain to a
  trusted CA and match the host name. This covers yt-dlp, the fetcher's own downloads, the health check and the
  service's other requests (feeds, search, SponsorBlock, Send logs). Those go through `ytfetch.py request` while
  the clock is wrong, because Node 8 cannot skip only the dates. Sign-in never skips the dates: with a wrong clock
  it fails with the clock error and you stay signed in, so signed-in feeds stop within about an hour until the
  clock is set. The skip only starts once the app has said `hello`, so the warning can show. The risk: someone
  who holds a certificate ever issued for one of these hosts by a trusted CA, expired or not, with its private
  key, could pose as that host.
  `hello` carries `clock` (the wrong date) and a `clock` event follows any change, so the app can warn the driver.
  The health check's TLS line says when the dates are skipped. A clock ahead of real time cannot be proven wrong:
  its error still says "Wrong head unit clock (date): set the car's date and time" and the video is not retried.
  Thumbnails keep the full check, so they do not show while the clock is wrong.
- `hello`: the app and the service say which version they are and what the service can do, so a new app knows
  what an older service lacks. The service README lists every command and event, and a test keeps that table in
  step with the code.
- New feeds `hist` (your watch history) and `liked` (your Liked videos), and a new `related` command with what
  YouTube plays after a video, kept 10 minutes. Feeds, search and related use the app's language and region.
- Shorts are no longer dropped: they come with `short: true` and the app decides whether to show them.
- Live streams and upcoming premieres come with `live: true` and no length.
- Lists go up to 100 videos (they stopped at 50).
- The History and Liked feed ids, the related videos and the Shorts handling come from @marilykinson-glitch's fork.
- Playback recovers instead of stopping. A buffer underrun from the car's player starts the sound again where it
  was (up to 3 times a minute), a failed audio start is tried once more, and a download that dies mid-video is
  fetched again (twice) while the sound plays on. A quality change keeps the place, even in the first 10 s, and a
  paused video stays paused. Quick taps (stop, quality, pause, seek) during a start no longer restart or lose the
  video. The underrun handling and the command-sequence tests (`tools/test_sequences.js`) come from
  @marilykinson-glitch's fork.
- Sound that does not start (#10): the audio start is now tried a second time, and the health check shows
  whether the car's audio service answers. This is not confirmed fixed yet: a log report from a car where it
  happens still helps.
- `health`: 12 checks (the service, Node, jap-node22, mgu-python, yt-dlp, the internet uid, the uplink lease,
  DNS, TLS to youtube.com, free space, the car's audio service, the control socket). A log report now ends with
  the same lines, redacted like the rest of the log.
- Security: the control socket is now open only to the RideTube app's own user. Before, every app on the head
  unit could use it. The service remembers that user across restarts, and makes the socket root only once
  RideTube is uninstalled. The service also no longer acts as root inside the folders the downloader writes to:
  it reads files there only as plain files and leaves deleting them to the downloader's user. It refuses to start
  if its cache folder is not root's own. Every app on the head unit can write the folder above MainApp's app
  registry, so the service trusts the registry only when MainApp (or root) owns each part of its path, with no
  symlink and nothing world-writable.
- Releases now ship `jap-node22` in RideTube's own catalog, the same file as mgu-apps publishes.
- Sound on 2021 head unit software (seen on `I_21w12` and `J18_21w42`): two Send logs reports showed the service
  never reaching the car's audio, because MainApp on those cars does not carry the description files the service
  read. The service now makes them itself from the head unit's own SOME/IP catalog, with the generator in the head
  unit's firmware, and falls back to a built-in description of what our car uses. This is not confirmed on those
  cars yet. When none of it works, the log and the health check say the car's software does not offer the audio
  connection RideTube uses, once, instead of the same error every minute. A Send logs report also says where each
  description came from, MainApp's version and what the catalog lists for the two audio services.

## App 0.3.14

- Romanian titles and channel names keep every letter. The fonts have the cedilla ş ţ Ş Ţ but not the comma-below
  ș ț Ș Ț that Romanian is written with, so "Știri și Țara" drew as "tiri i ara". A letter an atlas lacks now
  draws as the closest one it has: ș ț Ș Ț as ş ţ Ş Ţ, and an accented Latin letter outside the baked ranges
  (Vietnamese ạ ở, Latin Extended-B and Additional) as its base letter. The atlases are unchanged; an emoji or
  another script is still left out.

## App 0.3.13, service 0.3.12

- The progress bar follows a finger, in the player and in the podcast view while driving: dragged, the bar, the
  time and a bubble with the time it goes to (and its chapter) follow it, and the video goes there when it lets
  go; a tap on the bar jumps there. Pressing the controller on the bar still plays or pauses, and turning it still
  seeks 10 s a detent.
- A double tap on the left or right third of the video goes back or forward 10 s, each further quick tap 10 s
  more ("« 20 s"), as one seek once the taps stop. A single tap still shows or hides the controls, and a tap on a
  control is the control's. The podcast view while driving keeps its big buttons only.
- Service: the car's media player (the cluster, the media screen) can show the video's title, channel and
  thumbnail instead of "unknown title" and "unknown artist". BMW's media player is given only the audio file,
  so the service now writes them into it as standard MP4 tags. Videos already in the car's cache get them
  when they are fetched again.
- The steering wheel's next / previous buttons skip videos: next plays the next one in the row, shelf or playlist
  it came from, previous goes back to the start after 3 s, else to the one before it. Held, they seek instead
  (10 s a step, faster after 3 s), with one seek when let go. While browsing, a skip plays without bringing up the
  player. The car's media player never passes these buttons to an app, so the app reads
  the steering wheel's skip rocker itself (SteeringWheelPushButton), only while its own video is on. A car without
  that interface installs RideTube without it.
- Service: going back to the very start (Previous, or -10 s in the first 10 s) stays there. The car's player
  ignored a seek to 0:00, so the sound played on where it was and the picture jumped back to it a second later.
- Service: the `player metadata:` log line shows text values by their length only, so a log report never
  carries a title or a channel name.

## App 0.3.12, service 0.3.11

- Send logs to the developer: a new menu entry, and a button next to Try again when a video fails. It asks
  first, then sends the service's recent log and shows a short code to add to your GitHub issue (#10). Account
  details and the videos you watched are removed before anything leaves the car. If reporting is closed, busy or
  offline, it says so, and an older service says it needs an update.
- Service: `send_logs` sends the last 1500 lines of the service log (kept in memory) and the end of ytdec's log to
  the developer's log relay, only when the app asks. Account values (tokens, client id and secret, sign-in codes),
  e-mail addresses, VINs, public IP addresses, video titles and channel names are removed, URLs are cut to their
  host, and video, playlist and channel ids become tags (`v#1a2b`) that change with every report.

## App 0.3.11

- Cyrillic titles and channel names show every letter. The fonts the app draws with had only Latin letters, so
  "Поправка a B58" lost all its Cyrillic. Text with Cyrillic now draws from a companion font of the same weight
  and size, which also has every Latin letter the main fonts have, so mixed titles ("Café — Кофе",
  "Đorđe / Ђорђе") keep their accents. It covers Russian, Ukrainian, Belarusian, Bulgarian, Serbian, Macedonian
  and Kazakh. Latin-only text draws as before. The app grows by about 1 MiB (the companion fonts).

## App 0.3.10

- Playlists: a new page on the rail and in the Search menu with your playlists (Liked videos and the ones you
  made or saved), each with its first video's picture and its video count. A playlist opens as its videos; one
  played goes on through the rest of the playlist. Members-only videos are left out unless the setting is on, as
  in Watch later. Needs service 0.3.10: an older one says so on the page.
- A video played from a grid (Watch later, search results, a playlist) goes on through the whole grid, not just
  the rest of its row of four.

## App 0.3.9

- Close: the player's overlay (middle left), the podcast view while driving (after the controls) and the HMI menu
  (Close video) end the video at once: the service stops the sound, gives the speakers back and ends the decoder,
  nothing plays next, and the list it came from shows again. The service is unchanged (its `stop` command).

## Service 0.3.10

- Playlists: `playlists` lists the account's playlists from the TV app's Playlists page, or from the Save to
  playlist list when that page refuses or lists none; `playlist` gives one playlist's videos.
- A live video (or a premiere, or a live that just ended) now fails at once with "Live videos can't be played
  yet", with no retries. Before, it failed after two retries with yt-dlp's "m3u8 download detected but ffmpeg
  could not be found" (#2). YouTube offers those only as HLS, which needs ffmpeg, and the head unit has none.
- The video is picked from the plain https formats only, so an HLS format is never chosen for a normal video.

## Service 0.3.9

- Videos play again: each video's folder was 0700, so BMW's media engine (its own uid) could not open the audio
  and the car answered `ITEM_UNPLAYABLE`. The folders are now 0711: the engine opens the audio by name, and
  nobody can list them. Folders cached by 0.3.8 are fixed when they are played.

## App 0.3.8

- Search: the menu opened from the rail's Search stays open. Before, the video page came back over it about a
  second later, because the head unit keeps that page listed under the menu. The kit now shows the page only
  while it is the screen of ours that came to the front last.

## App 0.3.7, service 0.3.8

- Video while driving takes effect only once switched on while the car is parked.
- The download stops when less than 256 MiB is left free on the head unit.
- README: data use, tested on, uninstall.

## App 0.3.6, service 0.3.7

First public release.
