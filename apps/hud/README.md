# 헤드업 디스플레이 앱 (hud) — 준비 중

이 폴더는 개발 예정인 헤드업 디스플레이(HUD) 앱 자리입니다. 아직 앱 코드(`app.json`, `main.js`)가 없어 빌드되지 않고, `mgu-repo.json`에도 등록하지 않아 MGU Store에 표시되지 않습니다.

앱을 추가할 때는 다음 순서로 진행합니다.

1. 이 폴더에 `app.json`, `main.js`, `icon.png`를 넣습니다. 앱 ID(`app.json`의 `id`)는 차량에 설치되는 이름이므로 처음 정한 뒤에는 바꾸지 않습니다.
2. `mgu-repo.json`의 `components`에 이 앱을 추가합니다(`"path": "apps/hud"`, 빌드 설정은 마이튜브 항목과 같은 형식).
3. `python3 kit/tools/build.py <앱 ID>`로 빌드하고 테스트한 뒤 `main`에 올립니다.

이 폴더에는 하위 폴더를 만들지 마세요. 빌드 스크립트가 앱 폴더의 하위 폴더를 앱 데이터로 묶어 패키지에 넣습니다.
