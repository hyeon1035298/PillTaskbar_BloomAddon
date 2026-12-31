# 애드온 약속 (호스트, 런타임, Bloom)

`PillTaskbarHost.exe`, `PillTaskbarRuntime.dll`, Bloom이 함께 지키는 이름과 파일, 순서다. 상수는 `common/addon_protocol.h`(GPL 쪽)와 Bloom의 `AddonProtocol.cs`(MIT 쪽)에 같은 값으로 둔다. 하나를 바꾸면 둘 다 바꾸고 `kProtocol`을 올린다.

### 애드온마다 다른 이름: `addon/addon.conf`

같은 런타임·호스트 소스로 다른 모드의 애드온도 만든다. 애드온마다 다른 이름은 그 애드온의 `addon.conf` 한 곳에서 나온다(`KEY="값"` 줄). `tools/build-addon.sh`가 `ADDON_CONF`(기본 `addon/addon.conf`)를 읽고, `tools/make-identity.py`가 `gen/addon_identity.h`(`addon_protocol.h`가 이름을 조립함)와 `gen/identity.json`(`make-manifest.py`가 읽음)을 만든다. 아래 표와 본문의 `PillTaskbar`, `pill-taskbar`는 PillTaskbar의 값이다.

| 키 | 정하는 것 |
|---|---|
| `ADDON_ID` | 데이터 폴더 `<local>\addons\<id>`, `Local\Bloom.Addon.<id>.Host/Stop`, 창 클래스, `WH_MOD_ID`, addon.json `id` |
| `ADDON_NAME` | `<이름>Host.exe`, `<이름>Runtime.dll`, `<이름>.dll`, explorer 쪽 객체 `Local\<이름>.Config/Loaded/Unload/Unloaded/Runtime.%u` |
| `ADDON_VERSION` | `kVersion`, addon.json `version` |
| `ADDON_MOD_SRC`, `ADDON_MOD_VERSION` | 모드 소스(conf 기준 경로), `WH_MOD_VERSION` |
| `ADDON_WINDHAWK_MODS` | 거절 검사에 쓰는 Windhawk 모드 id(3절 코드 12) |
| `ADDON_SYMBOL_MODULES` | 호스트가 `symbols.txt`를 찾는 모듈. `:core`는 Client.Core 패키지 폴더(올라온 사본 우선), 나머지는 System32. 기호를 훅하지 않는 애드온은 빈 값(`""`)으로 둔다. 그러면 호스트는 기호 준비(모듈 확인, PDB 찾기와 받기)를 통째로 건너뛰고 바로 넣는다. `symbols.txt`에 이름이 하나도 없을 때도 같다 |
| `ADDON_TARGETS` | 런타임을 넣는 프로세스(`kTargets`). `explorer.exe`는 늘 있어야 하고, `ShellHost.exe`를 적은 애드온만 ShellHost에도 넣는다(4절 "ShellHost"). 아는 이름은 이 둘뿐이며 다른 이름은 빌드가 거절한다. 빼면 `explorer.exe`만. PillTaskbar만 둘 다 적는다 |
| `ADDON_DISASM` | `1`이면 런타임에 Zydis를 넣어 `Wh_Disasm`이 동작한다(약 450 KB). 빼거나 `0`이면 `PillRt_Disasm`은 늘 `FALSE`를 돌려주는 빈 함수이고(런타임 export 24개는 그대로), 모드 DLL이 `PillRt_Disasm`을 가져오면 빌드가 실패한다. `Wh_Disasm`을 부르는 PillTaskbar만 `1`이다 |
| `ADDON_SCHEMA`, `ADDON_FILE_SETTINGS`, `ADDON_VALUES_DEFAULTS` | `settings.schema.json`을 싣는지, 거기에 파일에 두는 항목(6절)도 넣는지, 모드 YAML 기본값을 덮는 JSON |
| `ADDON_EASY` | 스키마에 합칠 `settings.easy.json`(6절, conf 기준 경로, 비우면 없음) |
| `ADDON_WORDS` | 모드가 스스로 그리는 글의 일본어와 중국어 폴더(`ja.tsv`, `zh.tsv`, 줄마다 영어, 탭, 번역). 빌드가 `tools/make-words.py`로 소스의 `Tr(L"한국어", L"English")`와 대조해 빠지거나 남는 줄이 있으면 멈추고, `pill_words.h`를 만든다. 비우면 없음 |
| `ADDON_THIRD_PARTY`, `ADDON_NAME_KO/EN`, `ADDON_ABOUT_KO/EN`, `ADDON_LICENSE`, `ADDON_SOURCE`, `ADDON_MIN_BLOOM`, `ADDON_NEEDS` | 묶음의 고지 파일과 addon.json |

이름이 다르므로 두 애드온의 런타임이 한 explorer에 같이 들어가도 뮤텍스, 이벤트, 공유 메모리, `restart` 거절(같은 파일 이름의 런타임)이 서로 닿지 않는다. 하나만 일부러 같다: 스레드 멈춤 뮤텍스 `Local\Bloom.Addon.Suspend.<pid>`(`kSuspendMutex`)는 모든 애드온의 런타임이 함께 쓴다(4절 "내리기" 2). 런타임 export 이름 `PillTaskbarHookProc`, `WM_COPYDATA` 값, 데이터 폴더 안 파일 이름은 애드온마다 같다(각자 자기 모듈, 자기 창, 자기 폴더에 묻는다). 모드가 `Wh_ModInit` 말고 다른 콜백을 빼거나 인자 없는 `Wh_ModSettingsChanged()`를 쓰면 `addon/addon_entry.cpp`의 약한 기본 함수가 채운다(Windhawk와 같이: 빠진 것은 아무것도 안 함, 옛 형식은 다시 올리지 않음).

## 1. 폴더와 파일

| 무엇 | 위치 | 쓰는 쪽 | 읽는 쪽 |
|---|---|---|---|
| 배포 폴더(읽기 전용) | `<Bloom 설치 폴더>\addons\pill-taskbar\` | 설치 | Bloom |
| 실행용 복사본 | `<local>\addons\pill-taskbar\<version>\` | Bloom | 호스트, explorer |
| 데이터 폴더 | `<local>\addons\pill-taskbar\` | 아래 표 | 아래 표 |
| 사용자 값 | `<data>\addons\pill-taskbar\settings.json` | Bloom | Bloom |

`<local>`은 Bloom의 `Paths.Local`(보통 `%LOCALAPPDATA%\Bloom`), `<data>`는 `Paths.Data`(보통 `%APPDATA%\Bloom`)다. 개발 복사본(`--data`)은 호스트를 띄우지 않는다.

배포 폴더에 든 것: `addon.json`, `PillTaskbarHost.exe`, `PillTaskbarRuntime.dll`, `PillTaskbar.dll`, `symbols.txt`, `symbols-meta.txt`, `port-sources.txt`(아래 "옮겨 찾은 오프셋"), `THIRD_PARTY.md`, 릴리스 zip에는 `LICENSE`, `SOURCE.txt`도. Bloom은 `addon.json`의 `files`에 적힌 SHA-256을 확인하며 실행용 복사본을 만들고, 호스트를 그 복사본에서 띄운다. explorer가 DLL을 물고 있어도 Bloom 업데이트가 막히지 않게 하려는 것이다.

데이터 폴더 안:

| 파일 | 쓰는 쪽 | 읽는 쪽 | 내용 |
|---|---|---|---|
| `values.json` | Bloom | 런타임 | 모드 설정 값의 평평한 맵 |
| `host-state.json` | 호스트 | Bloom, 호스트 | 호스트 상태, 충돌 기록, 안전 모드 |
| `taskbar-ready.txt` | 호스트 | explorer 런타임 | 이번 프로세스에 허용한 모듈 키와 작업표시줄 갱신 알림 |
| `runtime-state.json` | 런타임 | Bloom, 호스트 | explorer 안 상태 |
| `runtime-panel-state.json` | ShellHost 안 런타임 | 호스트 | ShellHost 안 상태(4절 "ShellHost"). 모양은 `runtime-state.json`과 같다 |
| `prefs.json` | 모드, Bloom | 모드, Bloom | 모드가 쓰는 설정(아래 `prefs.json`) |
| `offsets\<모듈 소문자>_<GUID+age>.txt` | 호스트 | 런타임 | 기호 오프셋 |
| `offsets\<같은 이름>.ported`, `.portfail`, `.quarantined` | 호스트 | 호스트 | 옮겨 찾은 오프셋의 표시, 실패 기록, 격리(아래 "옮겨 찾은 오프셋") |
| `ported-guard.json` | 호스트 | 호스트 | 옮겨 찾은 오프셋을 쓰는 동안의 충돌 가드 |
| `symbols\<PDB>\<GUID+age>\<PDB>` | 호스트 | 호스트 | 받은 PDB(오프셋을 만든 뒤 지움) |
| `port-tmp\<PID>\` | 호스트 | 호스트 | 옮겨 찾기에 받은 옛 DLL과 PDB. 프로세스마다 따로 쓰고 끝나면 폴더째 지운다. 옮겨 찾기를 시작할 때 프로세스가 더는 없는 폴더(와 그 전 형식의 남은 파일)를 지운다 |
| `host.log`, `runtime.log`, `runtime-panel.log` | 각자 | 사람 | 기록. 1 MB를 넘으면 처음부터 다시 씀 |

JSON은 모두 UTF-8이고, 쓰는 쪽이 임시 파일에 쓴 뒤 이름을 바꿔 통째로 바꾼다.

### `values.json`

```json
{ "pill.enabled": 1, "pill.align": "left", "autohide.showDelay": -1, "$log": false }
```

- 키는 모드의 `그룹.키` 이름 그대로다. 값은 정수, `true`/`false`, 문자열이다. 런타임은 불리언을 0/1로 읽는다.
- 없는 키는 런타임이 모드 YAML의 기본값을 돌려준다(Windhawk는 0). 그래서 Bloom은 사용자가 바꾼 키만 써도 된다. Windhawk에서 가져온 값이 있으면 Bloom은 그것을 쓰고, 가져온 적이 없으면 `{}`를 쓴다.
- `$`로 시작하는 키는 런타임 설정이다. `$log`가 참이면 모드의 `Wh_Log`가 `runtime.log`에 남는다.
- 런타임은 이 파일이 바뀌면(내용이 실제로 다를 때만) 다시 읽고 모드의 `Wh_ModSettingsChanged`를 부른다.

#### Bloom이 자기 화면을 따라 정하는 키

설정 › 애드온 페이지에 따로 나오지 않고, Bloom이 테마가 바뀔 때마다(`Theme.Changed`, 유리 효과 스위치도 테마를 다시 적용한다)와 애드온을 시작할 때 쓴다(`AddonHub.FollowTheme`). 애드온 스키마에 그 키가 없으면 쓰지 않는다(옛 애드온).

| 키 | 값 | 뜻 |
|---|---|---|
| `pill.theme` | `dark`, `light` | Bloom이 보이는 라이트·다크. 모드 기본은 `system`(Windows 작업표시줄 테마) |
| `pill.glass` | `true`, `false` | Bloom의 설정 › 유리 효과(`Settings.Transparency`가 `off`가 아님). 기본 `true`라 켜져 있으면 파일에서 빠진다. 키가 없거나 파일이 없으면 유리 그대로(이전 동작) |
| `pill.uiStyle` | `default`, `dew` | Bloom의 테마(`Settings.UiStyle`). `default`는 기본, `dew`는 글래스다. 옛 Bloom이 남긴 `pebble`은 글래스, 모르는 값이면 기본이다. 테마를 알리는 키는 이것 하나다. 기본 `default` |

#### 숨은 작업표시줄을 붙잡는 창

다른 프로그램의 최상위 창에 창 속성 `PillTaskbar.HoldReveal`(값은 0이 아니면 무엇이든)이 있으면, 포인터가 그 창 위에 있는 동안 숨은 작업표시줄을 꺼내는 포인터 요청(가장자리 닿기, 마우스 올림, 트레이의 호버 타이머)을 모드가 버린다. 아일랜드도 그대로 있다. 포인터가 그 창을 벗어나거나 창·속성이 없어지면 원래대로다. Bloom의 화면 녹화 막대가 아일랜드·알약 자리에서 자라날 때 쓴다(`RecordBar`). 파일이나 설정을 거치지 않으므로 Bloom이 끝나도 남는 것이 없다.

#### 트레이 자리 창 속성

모드는 explorer에서 작업표시줄 창(`Shell_TrayWnd`, `Shell_SecondaryTrayWnd`)마다 창 속성 `PillTaskbar.TraySpan`에 알약 트레이의 화면 x 범위를 둔다. 값은 포인터 크기 정수 하나로, 아래 32비트가 왼쪽, 위 32비트가 오른쪽(둘 다 부호 있는 화면 픽셀)이다. 트레이가 없는 작업표시줄(보조 모니터)은 알약 전체의 범위다. 옆쪽(왼쪽·오른쪽) 작업표시줄은 이 속성 대신 `PillTaskbar.TraySpanY`에 화면 y 범위를 같은 꼴(아래 32비트가 위, 위 32비트가 아래)로 둔다. 레이아웃이 바뀔 때마다 고치고, 기능을 끄거나 모드를 내리면 지운다. 빠른 설정과 알림 센터를 놓을 때(`tray.panelsNearTray`) ShellHost 안의 모드와 explorer 안의 모드가 읽는다. 파일이나 공유 메모리를 쓰지 않으므로 explorer가 끝나면 함께 없어진다.

`pill.glass`가 거짓이면 모드는 알약 조각과 숨김 아일랜드가 알약으로 바뀌는 색을 블러·백드롭 없이 테마의 불투명한 색(`common/bloom_look.h`의 `solid`)으로, 폴더 창과 사용량 창도 그 불투명한 색으로 칠한다. 윤곽선은 그대로다. `Wh_ModSettingsChanged`가 알약과 아일랜드를 다시 그리므로 explorer를 다시 시작하지 않고 양쪽으로 바뀐다. 폴더 창은 다음에 열 때 반영된다.

두 테마의 색, 선, 그림자, 모양, 치수는 모든 애드온이 `common/bloom_look.h`의 표에서 가져온다. 값은 런처의 표와 같고, 유리 투명도 15~75에서 4.5:1(표시는 3:1)에 못 미치던 글자색과 표시색 몇 개, 밝은 글래스의 75~100 바탕색만 한 끗 다르다. 투명도는 100까지다(`GlassAt`). 75를 넘으면 흐린 배경이 옅어져 뒤 창이 또렷이 비치고(`Look::haze`), 글래스의 바탕색은 글자가 읽히는 만큼만 도로 진해지며, 글자색은 75에서의 색 그대로다. 이때 순백이나 순흑 창 위에서 본문은 4:1, 다른 글자는 3:1(강조색 글자는 2.75:1), 표시는 1.9:1까지 내려간다. `pill.uiStyle`의 값을 `bloom::StyleOf(uiStyle)`에 넘기면 테마가 된다. 그리는 쪽은 테마 이름을 묻지 않고 표의 값과 모양(`framed`, `tabs`, `calm`, `ownCorners`, `handle`, `type`)만 본다.

XAML로 그리는 창은 `common/bloom_xaml.h`의 부품으로 만들어 한 페이지가 두 테마를 모두 그린다. 창은 유리판(`Bubble`), 머리 줄(`Head`, `Seat`, `BackButton`, `HeadButtons`), 묶음(`Groups`)이고, 누르는 것은 버튼(`MakeButton`, `IconButton`, `ToggleKey`), 선택 칸(`MakeSegment`), 스위치(`Switch`), 줄(`OptionRow`, `RowKey`), 묻는 카드(`QuestionCard`)다. 높이는 세로 선(`MakeUpright`)과 가로 선(`MakeSlide`), 한도와 사용률은 눈금자(`MakeRuler`), 가는 선(`MakeBar`), 테두리(`MakeEdgeGauge`), 고리(`MakeRing`)로 그린다. 메뉴는 `common/bloom_menu.h`의 `MakeMenu`다.

- 누르는 것은 모두 XAML의 진짜 컨트롤이다. 그래서 Tab, 화살표, Enter, Space가 듣고 화면 낭독기가 이름을 읽는다. 포인터로 누를 때는 초점이 옮겨 가지 않는다.
- 강조색은 켜진 것, 값, 하나뿐인 주 버튼에만 쓴다. 창을 여는 까닭인 버튼은 `calm`이면 강조색 없는 면으로 둔다. 머리의 자리는 그 창의 일이 켜져 있는 동안 `Tones::on`을 받는다.
- 고른 줄은 `selected` 면이고, 펼쳐진 채 머무는 자리만 그 앞에 3 × 18 막대가 붙는다(`RowKey`의 `stays`).
- 움직임은 `common/bloom_motion.h`의 값을 쓴다. 값이 바뀐 손잡이와 막대는 스프링으로 따라가고, 사용자가 끌거나 키로 옮길 때는 바로 그 자리에 있다. Bloom의 애니메이션 설정, Windows의 애니메이션 효과, 배터리 절약을 따른다.
- 여러 줄로 접히는 글은 `Wrapped`로 만든다. 한글이 낱말 가운데서 끊기지 않는다. 그 글을 나중에 바꿀 때는 `Unbroken`을 거친다.
- 이벤트를 듣는 부품은 애드온의 `Handlers`에 해제할 것을 넣는다. 페이지를 다시 그리거나 창을 닫을 때, 그리고 내려가기 전에 비운다. `tools/panel-openings.h`가 창을 200번 여닫으며 남는 핸들과 GDI 개체를 센다.

글래스는 맑은 유리 틀이다(`Look::framed`). 읽는 것은 틀 안의 카드(`region`) 위에만 두고, 유리 바탕에는 제목, 묶음 이름, 버튼만 놓는다. 유리 바탕에 바로 놓는 것은 어느 테마에서나 `quiet`(옅은 글자), `piece`(버튼), `picked`(고른 것)로 그린다. 기본에서는 이 셋이 `faint`, `control`, `chosen`과 같다. 카드 위에 열려 카드를 가리는 것은 불투명한 `lifted`로 칠한다. 표에 없는 짝의 글자색은 `Readable(글자색, look, 면, 대비, On)`이 고른다.

유리가 뒤를 바꾸는 방식은 `Look::frost` 하나다. 흐린 배경의 채도를 바꾸고 밝기를 정한 범위로 모은다. 컴포지션으로 그리는 창은 `common/bloom_frost.h`의 효과를 쓰고, XAML 창은 그것에 맞춘 `AcrylicBrush`(`Look::glass`)를 쓴다.

강조색(`accent`, `accentCustom`), 유리 투명도(`glassTransparency`), 언어(`language`), 움직임(`animation`), 사용량의 모양과 남은 양 표시(`usageShape`, `usageLeft`)는 Bloom의 `settings.json`에서 온다. Bloom이 애드온에 넘기지 않으므로 explorer 안의 모드가 시작할 때와 그 파일이 바뀔 때 `common/bloom_settings.h`의 `PrefsFile`로 읽는다. 쓰지는 않는다. 파일이나 키가 없으면 새로 깐 Bloom의 기본값이고, Bloom이 쓰는 도중이라 읽히지 않으면 다음에 다시 읽는다. 작업표시줄에서 테마마다 다른 것은 다음과 같다.

| | 기본 | 글래스 |
|---|---|---|
| 알약 바탕 | 거의 불투명 | 유리 |
| 실행 중인 앱 | 단단한 면 | 옅은 면 |
| 쓰는 앱 | 밝은 단단한 면 | 밝은 유리 조각 |
| 사용량, `usage.shape`가 `style`일 때 | 로고와 숫자 아래 눈금자 | 로고 옆 숫자 아래 가는 선 |
| 사용량, `usage.shape`가 `bar`일 때 | 로고와 숫자 아래 막대 | 로고 옆 숫자 아래 가는 선 |

- 알약은 어느 테마에서나 한 덩이다. 유리는 뒤를 흐린 뒤 테마의 채도와 밝기 범위로 바꾸고 그 위에 표의 바탕색을 얹는다. `pill.blur`는 흐림의 세기, `pill.tintOpacity`는 바탕색의 진하기(50%가 표의 값, 100%가 불투명)다. 앱과 트레이의 두 조각을 이은 알약은 조각마다 자기 뒤만 흐리므로 이음매 색이 어긋나지 않게 더 약하게 흐린다.
- 알약의 모서리는 `pill.cornerRadius`에 테마의 판 모서리를 28로 나눈 만큼을 곱한 값이고, 알약 높이의 절반을 넘지 않는다.
- 쓰는 앱은 어느 테마에서나 면만으로 표시하고 아이콘 아래에 선이 없다. 창이 여럿인 앱은 면이 둘이고, 주의를 요청하는 앱은 경고색 면이다. 오류·완료·일시 중지된 작업은 Windows가 그리는 그대로다.
- 사용량의 모양은 `usage.shape`가 정한다. `style`(기본값)과 `bar`는 위 표대로이고 `ring`, `number`는 어느 테마에서든 고리, 로고와 숫자만이다. 모르는 값은 `style`이다. 숨김 아일랜드에서는 `ring`일 때만 고리를 그리고 그 밖에는 로고와 숫자만 보인다. 아일랜드 색은 `island.color` 그대로다.
- Bloom 단추는 가운데가 강조색인 꽃이다.

폴더 창과 그 메뉴, 사용량 창과 채팅도 같은 표의 판, 유리, 선, 그림자를 쓴다.

- 알약이 켜져 있으면 폴더 창의 바탕도 `pill.tintOpacity`를 따른다. `pill.blur`는 알약에만 쓰인다. 사용량 창은 `pill.glass`만 따른다.
- 폴더 창의 모서리는 `folders.cornerRadius`에 테마의 판이 기본보다 둥글거나 각진 만큼을 곱한 값이다. 기본에서는 이 값을 바꾸면 메뉴와 이름 칸의 모서리도 따르고, 글래스에서는 따르지 않는다(`ownCorners`).
- 사용량 창의 한도는 기본에서 눈금자, 글래스에서 가는 선이다.
- 글자는 `folders.popupScale`이 작아도 화면에서 12보다 작아지지 않고, 그만큼 칸과 줄이 커진다.
- 창 둘레에는 그림자가 닿는 만큼 빈 여백이 있고(작업표시줄 쪽은 `folders.popupGap`까지), 그 여백을 누르면 창이 닫힌다. 화면이 좁으면 그림자가 잘리고 내용의 자리는 줄지 않는다.

작업표시줄 창은 알약 조각 모양으로 잘려 있어 알약 자체의 바깥 그림자는 어느 테마에서도 그리지 않는다. `Wh_ModSettingsChanged`가 알약을 다시 그리므로 explorer를 다시 시작하지 않고 바뀌고, 폴더 창과 메뉴는 다음에 열 때 반영된다.

#### 메모리 정리 애드온의 수치

숨김 아일랜드는 메모리·CPU 사용률을 항목으로 보일 수 있다(`island.showMemory`, `island.showCpu`). 수치는 메모리 정리 애드온(Memory Clean)이 explorer 안에서 읽어 주 작업표시줄 창(`Shell_TrayWnd`)의 창 속성 `MemoryClean.Figures`에 둔다. 값은 포인터 크기 정수 하나다.

| 비트 | 뜻 |
|---|---|
| 0–7 | 메모리 사용률(%) |
| 8–15 | CPU 사용률(%), 지난 새로 고침 동안 |
| 16–17 | 그 애드온의 아이콘 모양: 0 선, 1 채움, 2 꽉 채움 |
| 24 | 애드온이 돌고 있으면 1 |

값이 바뀌면 그 애드온이 같은 창에 등록 메시지 `MemoryClean.FiguresChanged`를 `PostMessage`하고(wParam, lParam 0), 내려갈 때 속성을 지우고 한 번 더 보낸다. 이 모드는 작업표시줄 서브클래스에서 그 메시지를 받아, 메모리나 CPU를 보이는 아일랜드가 있을 때만 다시 그린다. 속성이 없으면(애드온이 없거나 꺼짐) 그 항목은 빠진다. 파일이나 공유 메모리를 쓰지 않는다.

### `host-state.json`

```json
{ "v": 1, "version": "0.1.0", "pid": 4321, "phase": "running", "reason": "",
  "progress": { "done": 0, "total": 0 },
  "safeMode": false,
  "loaded": { "pid": 1234, "created": 133000000000000000, "at": "2026-01-01T00:00:00Z" },
  "crashes": ["2026-01-01T00:00:20Z"],
  "at": "2026-01-01T00:00:30Z" }
```

- `phase`: `starting`, `symbols`(기호 준비, `progress`는 받은 바이트와 전체 바이트), `waiting`(작업표시줄을 기다리거나 충돌 뒤 쉬는 중), `injecting`, `running`, `stopping`, `stopped`, `failed`.
- `reason`(`failed`나 종료 때): `windhawk`, `noSymbols`, `download`, `pdbMissing`, `portCrashed`, `blocked`, `restart`, `crashes`, `unloadTimeout`, `error`. `pdbMissing`과 `portCrashed`는 코드 14의 자세한 이유다(3절). `waiting`에는 재시도를 기다리는 이유(`unloadTimeout`, `crashes` 등)도 쓴다. `running`일 때는 비어 있거나 `degraded`, `crashDisabled`, `own`, `native`, `standIn`, `widget`(3절)이다. `crashDisabled`는 반복 충돌 때문에 `disabledGroup`을 끈 상태다. `degraded`는 런타임이 필수 기호가 빠진 모듈을 훅하지 않은 채 돌고 있다는 뜻이다(`runtime-state.json`의 `degraded`).
- `host-state.json`에서 `phase`는 `running`일 수 있으며, 이때 `reason`은 독립 작업 표시줄이면 `own`, 원래 상태의 Windows 작업 표시줄이면 `native`, 호환 모드의 대체 실행이면 `standIn`, 별도 애드온이면 `widget`으로 기록된다.
- `symbolsSource`(선택): 기호를 준비한 뒤 `pdb`(모두 PDB에서 풂), `ported`(하나 이상 임시 오프셋), `partial`(일부 모듈이나 기본 루트에 필요한 주소가 빠짐), `none`(쓸 주소가 전혀 없음). 따로 배포되지 않는 XAML 모듈은 세지 않는다. `portedFrom`은 임시 오프셋의 출처를 쉼표로 잇는다. 옛 빌드의 파일 버전 또는 `layout`(새 DLL만으로 확인한 경우)이다.
- `symbolIndependent`(선택): PillTaskbar의 `partial`, `none`에서 기호에 의존하지 않는 기능을 나열한다. `autoHideTimers`(자동 숨김 지연), `folderLaunch`(폴더 실행), `panelPositioning`(패널 위치)이다. 설정을 켰다거나 훅이 성공했다는 표시는 아니다.
- `loaded`: 넣기 직전에 먼저 쓰는 explorer 기록(pid, 프로세스 생성 시각 FILETIME, 시각). 내린 뒤에는 `null`. `at`은 최초 주입 시각이다. `attachedAt`은 마지막으로 그룹을 추가한 시각, `groups`와 `added`는 각각 허용한 그룹과 이번에 추가한 그룹이다. `viewKey`, `trayKey`는 각 그룹의 실제 DLL 키다. 같은 그룹이라도 키가 달라지면 새로 붙인 것으로 본다.
- `crashes`: 센 explorer 충돌 시각들. `addonCrashes`는 그중 애드온 DLL에서 오류가 난 시각만 모은다. 10분보다 오래된 것은 셈에서 뺀다.
- `retryAfter`는 일시 중단을 풀 시각, `heldGroup`은 잠시 뺄 그룹이다(1: 보기, 2: 트레이). `trips`와 `tripGroup`은 충돌 횟수와 처음 의심한 그룹, `disabledGroup`은 계속 끌 그룹, `disabledKey`는 그 그룹을 담은 DLL의 키다. `panelTrips`는 ShellHost의 별도 횟수다.
- `safeMode`: 참이면 호스트는 넣지 않고 코드 10으로 끝난다. `--reset-safe-mode`로 띄우면 충돌 기록·중단 시각·모듈 표시와 함께 비운다.

### `runtime-state.json`

```json
{ "v": 1, "version": "0.1.0", "pid": 1234, "state": "running", "reason": "", "at": "2026-01-01T00:00:31Z" }
```

- `pid`는 explorer pid다. 호스트의 `loaded.pid`와 같을 때만 지금 explorer의 상태다.
- `degraded`(선택, `running`일 때만): 아직 기호를 쓸 수 없어 훅을 걸지 못한 모듈의 소문자 이름 목록. 예: `"degraded": ["taskbar.view.dll"]`. 나중에 모듈을 올리다 실패해도 런타임은 목록을 다시 쓰고 호스트는 알림을 받아 `host-state.json`에 반영한다. 런타임이 그 모듈의 훅을 실제로 적용한 뒤에만 목록에서 뺀다. 보기와 트레이가 한 DLL에 있어도 트레이만 실패하면 `systemtray.dll`로 표시한다.
- `state`: `starting`, `running`, `reloading`(설정 변경으로 모드 DLL을 다시 올리는 중), `initFailed`, `off`(모드가 설정 변경에 FALSE를 돌려줘 내려 둠), `refused`, `stopped`.
- `reason`: `initFailed`이면 `symbols`(필수 기호 없음이나 오프셋 파일 없음) 또는 `init`. `refused`이면 `windhawk`(Windhawk판 모드가 같은 explorer에 있음), `restart`(앞서 올린 모드 이미지나 다른 `PillTaskbarRuntime.dll`이 explorer에 남아 있음, explorer를 다시 시작해야 함), `protocol`(호스트의 `Config` 크기나 `kProtocol`이 런타임과 다름). `stopped`이면 비어 있거나 `leaked`(내릴 때 모드 DLL을 안전하게 풀 수 없어 explorer에 남겨 둠, 다음 넣기는 `restart`로 거절됨).
- `refused`와 시작 때의 `initFailed`는 `Unload`가 올 때까지 `Loaded`를 켠 채 그 상태로 남고, 내린 뒤에도 `stopped`로 덮지 않는다. 호스트는 언제 읽어도 이유를 본다.
- 런타임은 `starting`을 쓴 뒤에 `Loaded`를 켠다. 그래서 `Loaded`를 본 호스트가 읽는 파일은 앞 런타임의 `stopped`가 아니다.
- 같은 explorer에 다른 런타임이 아직 있으면(뮤텍스 `Local\PillTaskbar.Runtime.<pid>`를 5초 안에 얻지 못함) 두 번째 런타임은 이 파일도 이벤트도 건드리지 않고 조용히 끝난다. 호스트는 `Loaded`가 켜져 있으면 넣지 않으므로 이 길은 경합에서만 생기고, `Loaded`를 못 받으면 `Unload`를 켜고 늦은 종료나 explorer 교체를 기다린다.
- `refused`가 실행 중에 생길 수도 있다. 설정 변경으로 모드를 다시 올리다가 모드를 풀 수 없으면 `refused`/`restart`로 남고 모드 없이 `Unload`를 기다린다. 다시 올릴 때 필수 모듈의 임시 오프셋이 원인이면 처음 넣을 때처럼 걷고 14로 끝난다. 정식 오프셋에 필수 이름이 없으면 설정을 계속 지켜본다. 설정이 바뀌어 그 이름이 필요 없어지면 같은 런타임이 모드를 다시 올린다.

### `taskbar-ready.txt`

PillTaskbar의 explorer에만 `Config.flags`의 비트 값 4를 켠다. 호스트는 임시 오프셋의 충돌 가드를 먼저 켜고 이 파일을 통째로 교체한다. 첫 줄은 `<pid>:<세대>` 또는 `<pid>:<세대>:rebuild`, 다음 줄부터 한 줄에 한 모듈 키(`<소문자 파일 이름>_<GUID+age>`)다. 경로·주소는 없다. 런타임은 pid와 메모리에 올라온 모듈의 키가 일치할 때만 오프셋을 읽고, 파일 형식·빌드·주소 범위 검사는 그대로 한다.

트레이가 `Taskbar.View.dll`에 들어 있으면 `embedded:<보기 키>` 줄이 그 위치를 알린다. 이 줄 자체는 어느 쪽도 허용하지 않는다. 보기에는 접두어 없는 보기 키, 트레이에는 `tray:<보기 키>`가 각각 있어야 한다. 따로 배포된 트레이는 기존처럼 `systemtray.dll_<GUID+age>` 키를 쓴다. 보기를 막아도 트레이를 허용할 수 있고 그 반대도 가능하다.

런타임은 설정 폴더의 기존 알림으로 세대 변경을 받는다. 제어 스레드에서 설정 변경·종료와 겹치지 않게 `PillAddonCallbacks` 끝의 선택 콜백 `taskbarChanged`를 부른다. 훅을 만들기 **전** 기호 때문에 멈춘 그룹만 다시 시도한다. 이미 적용했거나 적용 도중 실패한 훅은 다시 걸지 않는다. 이전 콜백 표에는 이 항목이 없으므로 표 크기를 먼저 확인한다.

Bloom이 읽는 `host.protocol`은 1이다. 호스트와 런타임 사이에서는 `Config` 끝의 `hookProtocol`이 2이고 크기·버전이 모두 일치해야 한다. 런타임과 모드 사이에서는 `PILL_ADDON_API_VERSION`이 2다. `WH_HOOK_SYMBOLS_OPTIONS`는 실제 크기가 충분할 때만 끝의 논리 그룹과 재시도 가능 표시를 쓴다. 기호가 없어 대신 거는 템플릿 훅에도 같은 그룹 허용 규칙을 적용한다. 다른 이름이 같은 주소로 접혔으면 그 주소를 다시 걸지 않는다.

### 오프셋 파일

`offsets\<모듈 소문자 파일 이름>_<GUID 32자리 대문자><age 16진>.txt`, 한 줄, Windhawk 기호 캐시와 같은 모양이다.

```
1#taskbar.dll#<TimeDateStamp 10진>-<SizeOfImage 10진>#<기호>#<RVA 10진>#<기호>##...
```

RVA가 빈 기호는 "찾아봤지만 이 모듈에 없음"이다(옮겨 찾은 표에서는 "옮기지 못함"도 빈 값이다). 파일에 아예 없는 기호는 런타임이 없음으로 다루고 기록에 남긴다. 호스트는 `symbols.txt`(모드 소스의 `LR"(…)"` 기호 문자열을 빌드 때 뽑은 목록, 한 줄에 하나)의 모든 이름을 실제로 있는 모듈(`taskbar.dll`, `Taskbar.View.dll`, `SystemTray.dll`)마다 찾는다. 어느 기호가 필수인지는 런타임의 `HookSymbols`가 모드의 표를 보고 정한다.

PillTaskbar에서 `Taskbar.View.dll`의 표에 `winrt::SystemTray::implementation::` 주소가 있으면 트레이 묶음도 그 DLL에서 찾는다. 없으면 `SystemTray.dll`이 로드될 때 그 표에서 찾는다. 기본 작업표시줄의 XAML 루트에는 `CTaskBand`의 `ITaskListWndSite` 가상 함수 표, `GetTaskbarHost`, `taskbar.dll`의 `_Decref`가 필요하다. 프레임 필드는 `FrameHeight`나 이전 빌드의 `TryLoadTaskbarFrameFromXamlExtension`에서 확인한다. 필드를 확인하지 못하면 그 루트를 읽지 않는다.

### 옮겨 찾은 오프셋

Microsoft가 새 Windows 빌드의 PDB를 아직 올리지 않았으면 기호 서버가 404로 답한다. 이때만 호스트는 같은 모듈의 옛 공개 빌드에서 기호 위치를 옮겨 찾거나, 새 파일 자체에서 확인한다. 새 PDB를 찾을 때 시간 초과나 연결 실패는 `download`로 끝난다. PillTaskbar는 404 뒤에 주소를 확인할 수 없는 모듈은 표를 쓰지 않고 그 모듈의 기호 없이 계속한다. 기존 표가 남았거나 격리된 경우, 파일을 읽지 못한 경우에는 이 예외를 적용하지 않는다.

- **모듈마다.** `--resolve-symbols`는 전체 결과 중 가장 나쁜 코드를 돌려준다(1 > 11 > 14 > 0). `--serve`는 `taskbar.dll`의 결과를 먼저 본다. 이 모듈을 쓸 수 있으면 `Taskbar.View.dll`과 `SystemTray.dll` 중 준비된 것만 더한다. DLL 자체가 없는 빌드는 그 DLL의 PDB를 주기적으로 찾지 않는다. DLL이 실제로 올라왔는데 기호가 없으면 그때 경로를 다시 확인한다.
- **재시도.** 처음 넣기 전에 선택 모듈도 기존 다운로드 제한 안에서 정식 PDB를 찾는다. 새 이름이 빠진 캐시만으로 기호가 없다고 판단하지 않는다. 선택 모듈의 PDB가 404일 때만 해당 모듈의 임시 오프셋 찾기를 뒤로 미룬다. 임시 오프셋은 원래의 확인 절차를 거친다. 필수 모듈의 다운로드가 실패하면 3초 뒤 한 번 더 시도한 뒤에 14로 끝난다. 선택 모듈은 호스트가 따로 받아 가드를 먼저 갱신하고 허용 목록에 더한다. 다운로드 실패 때 3초 뒤 한 번, 그 뒤에는 Bloom이 14를 다시 시도하는 간격(30분)으로 그 모듈만 받는다. `--no-download`는 받지 않는다.
- **출처.** 사용자 데이터 폴더의 옛 `offsets\<모듈>_*.txt`(내용의 stamp-size가 msdl 키다)와 호스트 옆 `port-sources.txt`를 함께 본다. `port-sources.txt`의 줄은 `<모듈> <파일 버전> <msdl 키> [SHA-256]`(모듈마다 새 것부터)과 `deny <모듈> <msdl 키>`다. 빌드가 `tools/port-sources.txt`에서 그 애드온의 `ADDON_SYMBOL_MODULES` 줄만 옮긴다. 새 파일과 같은 갈래(VS_VERSIONINFO의 major.minor.build)이고 그보다 오래되었으며 `deny`가 아닌 빌드를 새 것부터 두 개까지 시도한다. PillTaskbar의 세 모듈은 이 조건에 맞는 후보가 없을 때만 다른 갈래의 옛 빌드까지 같은 검증을 거쳐 시도한다. 목록에 없는 로컬 빌드는 버전을 알려고 그 DLL을 먼저 받는다(두 개까지). 이 받기가 404가 아닌 이유로 실패하면 그 빌드만 건너뛰고 나머지 후보를 시도한다. 받은 파일은 시도가 끝나면 지우고 따로 캐시하지 않는다. 그래서 건너뛴 빌드가 있는데 나머지로 옮겨 찾지 못하면, 판정이 끝난 것은 아니지만 `.portfail`을 2시간(`retry=120`) 동안 남긴다. 시작할 때마다 나머지 후보의 DLL과 PDB를 다시 받지 않게 하려는 것이다. `--no-download`에서는 남기지 않는다.
- **받기와 확인.** 기호 서버에서 받는 파일마다 크기와 시간에 한도가 있다. PDB는 512 MB(이 애드온들 모듈의 PDB는 10~50 MB), 옛 DLL은 키의 SizeOfImage에 4분의 1과 1 MB를 더한 만큼(파일은 SizeOfImage의 0.98~1.02배)이다. `Content-Length`가 한도보다 크면 받기 전에, 받는 중 넘으면 그 자리에서 끊는다. 느린 회선은 끊지 않는다. 5분 동안 300 KB(초당 1 KB)도 오지 않으면 멈춘 것으로 보고 끊는다. 모두 `download` 실패로, 기억하지 않는다. 옛 DLL은 msdl에서 키로 받아 `port-tmp\<PID>`에 둔다. stamp와 size가 키와 같아야 하고, `port-sources.txt`가 SHA-256을 주면 그것과 같아야 한다. 주지 않으면 Microsoft 서명(파일에 든 Authenticode나 이 PC가 아는 카탈로그)이 있어야 한다. 옛 PDB는 `symbols`, Windhawk 캐시(읽기만), msdl 순서로 찾는다. 출처가 로컬 오프셋 파일이면 옛 PDB가 그 파일의 주소를 모두 그대로 내야 한다.
- **멈춤.** 받은 DLL의 해시·서명 확인, 옛 PDB 읽기, 엔진은 작업 스레드에서 돈다. 그동안 주 스레드는 창 메시지와 넘겨받은 명령을 처리하고 Stop을 본다. 멈추라고 하면 아무것도 쓰거나 기억하지 않고 끝낸다. 옛 PDB 읽기와 엔진은 취소 표시를 보고 1초 안팎에 멈춘다. 작업 스레드가 5초 안에 끝나지 않으면 프로세스와 함께 끝낸다.
- **새 빌드 확인.** 엔진은 분석 전에 새 DLL의 TimeDateStamp, SizeOfImage, RSDS GUID와 age가 오프셋 파일 이름과 내용에 쓸 값과 같은지 본다. 그사이 파일이 바뀌었으면 그 시도는 실패로 끝나고 기억하지 않는다.
- **새 파일만으로 확인하는 경로.** `taskbar.dll`에서는 주·보조 작업표시줄의 가상 함수 표와 호스트 반환 방식, 참조 해제, 프레임 접근 코드를 함께 확인한다. XAML 모듈에서는 런타임 클래스 이름, 생성자에서 인터페이스 표를 넣은 위치, `IFrameworkElementOverrides`의 포인터 보정과 메서드 순서를 대조한다. 근거가 엇갈리면 쓰지 않는다. 옛 PDB가 없어도 이 경로로 확인한 주소는 같은 격리·교체 규칙을 따르는 임시 오프셋이다.
- **쓰는 규칙.** 옮겨 찾기 엔진은 `symbols.txt`의 이름마다 `ported`, `absent`(옛 PDB에도 없음), `ambiguous`, `notfound`를 낸다. `symbols-meta.txt`(`이름<TAB>req|opt`, 모드의 `SYMBOL_HOOK` 넷째 칸이 글자 그대로 `true`일 때만 `opt`)에서 필수인 이름 가운데 옛 PDB에 있는 것이 하나라도 `ported`가 아니면 그 모듈은 아무것도 쓰지 않는다. PillTaskbar의 기본 루트 세 이름은 옛 PDB에 없어도 `taskbar.dll`에 모두 필요하다. XAML 모듈에 복제된 `_Decref`는 필수가 아니다. 쓸 때는 `ported`만 RVA를 넣고 나머지는 빈 값이다. 이미지 머리 안이나 밖의 RVA, 옛 빌드에서는 따로였는데 새 빌드에서 한 주소에 모인 이름도 빈 값이 된다. 엔진이 구분하지 못하는 경우가 하나 있다. 새 빌드에서 시그니처만 바뀌고 마스크한 본문은 같은 overload다. 새 인수를 본문이 읽지 않거나 레지스터 그대로 넘기면 두 바이너리에 차이가 없어, 옛 이름이 새 overload로 옮겨진다(백테스트 taskbar 9444→9549의 `CTaskBand::_UpdateItemIcon`. 같은 종류로 보이는 `FtmBase::CanCastTo`와 함께 add-on이 쓰는 이름은 아니다). 근거를 하나 더 요구해도 막히지 않고, 본문 증명만으로 받는 길을 막으면 필수 이름(`TaskbarHost::FrameHeight` 등)을 잃는다. 훅할 이름을 고를 때 이 점을 본다.
- **곁 파일 `.ported`.** `key=value` 줄이다: `engine`, `host`, `source`(파일 버전과 키 또는 `layout`과 대상 키), `sourceKind`(`local`, `shipped`, `layout`), `sources`(옮겨 찾기를 시작한 후보, `.portfail`과 같은 꼴), `date`, `lastProbe`, 그리고 이름마다 `name=<결과>\t<RVA 16진>\t<근거>\t<이름>`. 곁 파일을 먼저 쓰고 오프셋 파일을 통째로 나중에 쓴다. 곁 파일이 있는 오프셋은 임시다.
- **진짜로 바꾸기.** 임시 오프셋이 있으면 시작할 때 6시간에 한 번까지 진짜 PDB를 다시 찾는다. 찾으면 평소처럼 풀어 오프셋을 덮어쓰고, `host.log`에 `port diff: N same, M differ: <이름>`을 남긴 뒤 곁 파일, `.portfail`, `.quarantined`를 지운다. 못 찾으면 `lastProbe`만 고친다.
- **낡은 임시 오프셋.** 시작할 때마다 곁 파일을 다시 본다. 곁 파일이 읽히지 않거나, `engine`이 지금 호스트의 엔진 버전과 다르거나, `source`의 키가 지금 `port-sources.txt`에서 `deny`이면 그 오프셋은 믿지 않는다. 오프셋 파일을 먼저 지우고(지워진 것을 확인한 뒤에만) 곁 파일을 지운 다음, 그 모듈은 처음부터 다시 진짜 PDB를 찾고 없으면 다시 옮겨 찾는다. 엔진을 고치면 엔진 버전을 올려, 앞선 엔진이 옮긴 오프셋을 이렇게 다시 만들게 한다.
- **실패 기억 `.portfail`.** 옮겨 찾지 못하면 `engine`, `host`, `sources`(후보 키와 `deny` 키), `at`, `why`를 남긴다. 엔진·호스트 버전·후보가 같으면 24시간 동안 다시 받지 않는다(Bloom의 30분 재시도). 기간이 다르면 `retry`(분)를 적는다. 지금은 버전 확인이 실패한 빌드를 건너뛴 시도의 2시간뿐이다. 계속 실행할 수 없으면 이유는 `pdbMissing`이다. 곁 파일도 이 `sources`를 적어 둔다. 출처에 대한 판정(404, 해시·서명·버전·키 불일치, 로컬 오프셋 파일과 어긋남, 필수 이름을 옮기지 못함)만 기억한다. 받은 파일을 읽지 못함, dbghelp나 엔진의 실패, 오프셋 쓰기 실패 같은 이 PC의 일시적인 문제는 기억하지 않고 `download`로 끝나 다음 시작에 다시 시도한다. 오프셋 쓰기에 실패하면 먼저 쓴 곁 파일도 지운다.
- **런타임이 거부할 때.** `symbols-meta.txt`의 `opt`는 어느 한 훅 표에서라도 선택이면 붙으므로, 다른 표에서는 필수인 이름이 임시 오프셋에서 비어 있을 수 있다. 런타임이 임시 오프셋으로 `taskbar.dll`의 `initFailed`, `symbols`를 내면(넣을 때나 이어받은 런타임이 `starting`에서 그렇게 끝날 때) 호스트는 11로 끝내지 않는다. 실패한 `taskbar.dll`에 대해서만 곁 파일의 `sources`로 `.portfail`을 쓰고 오프셋과 곁 파일을 지운 뒤(지운 키는 가드에서도 뺀다) 14, `pdbMissing`으로 끝난다. Bloom이 30분마다 다시 띄우고, 진짜 PDB가 나오면 그것으로 풀린다. 다만 진짜 PDB로 푼 모듈이 원인이면 예전처럼 11로 끝나고 임시 오프셋은 그대로 둔다. 그 모듈의 오프셋에서 `symbols-meta.txt`의 필수 이름이 비어 있고, 같은 모듈의 옛 빌드 진짜 오프셋 파일에는 그 이름의 주소가 있는 경우다(Microsoft가 그 모듈에서 이름을 뺐으니 모드를 고쳐야 한다). 오프셋 파일마다 `symbols.txt`의 이름을 모두 적으므로, 이름이 그 모듈의 것인지는 옛 빌드의 파일로만 안다. 그래도 이번 실행의 다른 모듈(진짜든 임시든) 오프셋에 주소가 있는 이름은 세지 않는다. 템플릿이나 COMDAT 이름은 그 이름을 훅하지 않는 모듈의 PDB에도 있기 때문이다. 옛 빌드 파일이 없으면 14로 간다.
- **충돌 가드 `ported-guard.json`.** `{ "v": 1, "keys": ["taskbar.dll_<GUID+age>"], "armedAt": "…" }`. 임시 오프셋으로 넣거나 이어받기 전에 켜고, 임시 오프셋이 모두 진짜로 바뀔 때까지 둔다. 켜져 있는 동안 explorer가 한 번이라도 충돌하면(4절 "지키기"의 판단, 넣은 뒤 지난 시간과 상관없음) 그 키마다 `.quarantined`(이유, 시각, 출처, `engine`)를 쓰고 임시 오프셋과 곁 파일을 지운 뒤 새 explorer에서 격리된 키 없이 다시 준비한다. 필수 모듈을 쓸 수 없으면 14로 끝난다. 곁 파일은 오프셋 파일이 지워진 것을 확인한 뒤에만 지운다. 오프셋 파일을 지우지 못한 키는 가드에 남고, 시작할 때 `.quarantined` 옆에 남은 오프셋은 쓰지 않고 지운다. 앞선 호스트가 explorer와 함께 죽어 남긴 `loaded`에서 충돌 이벤트를 찾아도 같다. 격리된 빌드는 진짜 PDB가 나올 때까지 같은 엔진으로는 다시 옮겨 찾지 않는다. `.quarantined`의 `engine`이 지금 엔진과 다르면 그 기록을 지우고 새 엔진으로 옮겨 찾는다. 새 결과도 임시 오프셋이므로 쓸 때 가드가 다시 켜진다. `engine`이 없는 기록은 모든 엔진을 막는다.

## 2. 호스트 명령줄

```
PillTaskbarHost.exe --serve <Bloom PID> --bloom <Bloom.exe 경로> --bloom-local <Paths.Local>
                    [--reset-safe-mode] [--log] [--mod <파일 이름>|none]
PillTaskbarHost.exe --stop
PillTaskbarHost.exe --safe-mode
PillTaskbarHost.exe --resolve-symbols --bloom-local <폴더> [--no-download] [--no-windhawk-cache] [--dump <폴더>]
                    [--simulate-404 <모듈>]
```

- `--serve`: 평소 실행. Bloom이 `ArgumentList`로 띄운다.
- 한 번만 실행: `Local\Bloom.Addon.pill-taskbar.Host` 뮤텍스. 이미 떠 있으면 두 번째 실행은 자기 명령줄을 `WM_COPYDATA`(`dwData = 0x50544831`)로 첫 호스트의 숨은 창(클래스 `Bloom.Addon.pill-taskbar.Host`)에 넘기고 0으로 끝난다. 다만 `--serve`인데 `host-state.json`의 `version`이 자기와 다르면, 먼저 `--stop`을 넘기고 뮤텍스가 풀리기를 15초까지 기다린 뒤 자기가 첫 호스트가 된다(애드온 업데이트). 끝나기로 한 호스트(Bloom이 돌아오지 않아 멈추는 중 등)는 넘겨받은 `--serve`를 거절하고, 거절당한 두 번째 실행은 같은 식으로 뮤텍스를 15초까지 기다려 자기가 첫 호스트가 된다. 15초가 지나도 뮤텍스가 풀리지 않으면 요청한 Bloom이 살아 있고 새 Stop을 구분할 수 있을 때만 뮤텍스·Bloom 종료·Stop을 함께 기다린다. 아니면 오류로 끝난다. 기다리는 동안 `Local\Bloom.Addon.pill-taskbar.Stop`이 켜지면 옛 호스트가 끝나기를 같은 시한까지 기다린 뒤 일을 맡지 않고 0으로 끝난다.
- `--stop`: 런타임을 내리고(아래 4절) 끝난다. 이벤트 `Local\Bloom.Addon.pill-taskbar.Stop`을 켜는 것과 같다. 떠 있는 호스트가 없는데 런타임이 남아 있으면(호스트가 죽음) 직접 내린다. ShellHost 안에 남은 것도 같이 요청하고(`ADDON_TARGETS`에 `ShellHost.exe`가 없는 애드온도: 예전 버전이 남긴 것), 둘을 합쳐 10초까지 기다린다.
- `--safe-mode`: `safeMode`를 켜고 `--stop`처럼 내린다. 떠 있는 호스트가 없으면 남은 런타임을 `--stop`처럼 직접 내리고 파일을 고친다.
- `--reset-safe-mode`: Bloom의 [다시 켜기]. 시작할 때 `safeMode`와 충돌·일시 중단 기록을 비운다.
- `--log`: 런타임의 `Wh_Log`를 처음부터 켠다.
- `--mod none`: 런타임만 넣는다(주입 시험용). `--mod <파일>`: 같은 폴더의 다른 모드 DLL(충돌 시험용).
- `--resolve-symbols`: 기호만 준비하고 끝난다. `--no-download`는 아무것도 받지 않고 캐시만 쓴다. 옮겨 찾기도 옛 DLL과 PDB를 받지 않고, 옛 DLL은 캐시하지 않으므로 옮겨 찾기는 늘 실패한다. 그래서 진짜 PDB가 캐시에 없는 모듈은 14(`download`, `.portfail` 없음)로 끝난다. 이미 있는 임시 오프셋은 아직 믿을 수 있으면(엔진 버전이 같고, 근원 빌드가 `deny`가 아니고, 격리되지 않았으면) 진짜 PDB를 다시 찾지 않고 그대로 쓴다. 믿을 수 없게 된 것은 지워지고, 다시 옮겨 찾을 수 없으니 14로 끝난다. `--dump`는 모듈마다 `names-<모듈>.txt`(`RVA 16진\t이름`)를 쓴다. `--simulate-404 <모듈>`(시험용)은 그 모듈의 PDB를 캐시도 서버도 보지 않고 "공개 안 됨"으로 다뤄 옮겨 찾기를 끝까지 돌린다. 이때 쓰는 곁 파일은 `lastProbe`를 0(`1601-01-01T00:00:00Z`)으로 적으므로 다음 보통 실행이 곧바로 진짜 PDB를 찾는다. 시늉한 404는 탐색으로 치지 않아 `lastProbe`를 고치지 않는다. `--serve`와는 함께 쓸 수 없다.

## 3. 종료 코드

| 코드 | 뜻 | Bloom 상태 줄 |
|---|---|---|
| 0 | 정상(멈춤 요청, Bloom이 사라지고 유예가 끝남) | 꺼짐 또는 다시 띄움 |
| 1 | 그 밖의 오류 | 5초, 30초 뒤 두 번만 다시 띄움 |
| 10 | 정상 실행 없이 explorer 충돌이 반복돼 한 그룹만 끌 수 없거나 안전 모드를 요청함 | 멈춤, [다시 켜기] |
| 11 | 필수 기호가 이 Windows에 없음 | 기호 없음 |
| 12 | Windhawk에서 같은 모드가 켜져 있고 Windhawk가 그것을 올릴 수 있음(아래) | Windhawk에서 켜져 있음 |
| 13 | 코드 무결성(SAC)이 DLL을 막음 | 보안 기능이 막음 |
| 14 | 기호 파일을 받지 못함. `reason`이 `pdbMissing`이면 Microsoft가 PDB를 아직 올리지 않았고 옮겨 찾기도 안 됨, `portCrashed`면 옮겨 찾은 오프셋으로 explorer가 충돌해 격리함, `download`면 연결 문제 | 받지 못함, [다시 시도] |
| 15 | explorer를 다시 시작해야 함(앞서 올린 모드나 런타임 이미지가 explorer에 남아 있음, `runtime-state`의 `refused`/`restart`) | explorer 다시 시작 필요 |

코드 15는 이전 호스트와의 호환을 위해 남아 있다. 현재 호스트는 `refused`/`restart`를 받으면 거절한 런타임을 내리고 `failed`/`restart`로 explorer가 바뀌기를 기다린다. 호스트가 explorer를 다시 시작하지는 않는다.

코드 12의 규칙. 레지스트리만으로는 아무것도 올라가지 않고 Windhawk 엔진이 올린다. 그래서 `ADDON_WINDHAWK_MODS`의 어느 id가 `HKLM\SOFTWARE\Windhawk\Engine\Mods\<id>`에서 꺼져 있지 않을(`Disabled`가 0이거나 없음) 때, 다음 가운데 하나면 충돌이다: `windhawk.exe` 프로세스가 있음, `windhawk` 서비스가 스스로 시작함(시작 유형 자동, 지연 자동 포함), explorer에 그 모드 DLL(`<id>_…`)이 이미 있음. Windhawk가 돌지 않고 서비스가 수동이거나 없으면 넣는다. 사용자가 할 일은 셋 중 하나다: Windhawk에서 그 모드 끄기, Windhawk 서비스를 수동 시작으로 두고 Windhawk 끄기, Windhawk 지우기. 호스트는 레지스트리와 서비스를 읽기만 한다.

`--serve --stand-in`으로 실행하면 PillTaskbar는 `values.json`에서 `taskbar.mode`를 읽는다. 이 키가 없거나 `own`이면 Explorer에 DLL을 불러오지 않고 `PillBar.exe`를 실행한다. 이 모드에서 `pill.enabled`가 꺼져 있으면 Windows 작업 표시줄을 그대로 둔다. `windows`를 지정하면 호환 모드를 쓴다. `--stand-in`이 없으면 호스트는 호환 경로를 유지한다.

Brightness, KeepAwake, MemoryClean도 `--serve --widget`을 지원한다. 호스트는 애드온을 별도 프로세스로 실행하고 준비될 때까지 기다린다. `--widget`과 `--stand-in`은 함께 쓸 수 없다.

`windows` 모드이면서 `--stand-in`을 함께 쓴 경우에만 호환 경로가 실패할 때 호스트가 독립 작업 표시줄을 대체 수단으로 쓸 수 있다. 코드 11, 13, 14로 끝날 자리와, 쓸 주소가 하나도 없어(`symbolsSource`가 `none`) 알약을 그릴 수 없는 자리에서 호스트가 남아 옆에 있는 `PillBar.exe`(`own/README.md`)를 대역으로 띄운다. 이때 `host-state.json`은 `running`에 `standIn`이다. 대역은 Bloom이 끝나거나 `--stop`, `--safe-mode`가 오면 내려간다. 14였으면 30분마다 넣기를 다시 해 보고 되면 대역을 내린다. 안전 모드(10), Windhawk(12), 다시 시작 필요(15), 그 밖의 오류(1)에서는 띄우지 않고, 1분도 못 버틴 대역은 다시 띄우지 않고 원래 코드로 끝난다.

Bloom은 종료 코드 10–13과 15 뒤에는 스스로 다시 띄우지 않는다. 14 뒤에는 애드온이 켜져 있는 동안 30분마다 다시 띄운다(Bloom 1.4.1부터).

## 4. 순서

### 넣기

1. 호스트가 기호를 준비한다. 있는 모듈의 디스크 파일에서 RSDS를 읽고, 오프셋 파일이 없으면 PDB를 데이터 폴더 `symbols`, Windhawk의 `C:\ProgramData\Windhawk\Engine\Symbols`(읽기만), msdl 순서로 찾아 dbghelp로 푼다. msdl이 404면 옮겨 찾는다(1절 "옮겨 찾은 오프셋"). 임시 오프셋을 쓰게 되면 충돌 가드를 켠다.
2. 준비 전후에 `Shell_TrayWnd`의 창·스레드·pid를 확인한다. `%WINDIR%\\explorer.exe`가 소유한 창만 대상이며 다른 프로그램의 같은 클래스는 건너뛴다. 없으면 `TaskbarCreated`를 기다린다. 기호를 준비하거나 이전 런타임을 내리는 사이 대상이 달라지면 새 창을 찾는다.
3. `Local\PillTaskbar.Loaded.<pid>`가 이미 켜져 있고 같은 버전의 런타임이 살아 있으면 이어받는다. 버전이 다르면 `Unload`를 켜고 `Unloaded`를 10초까지 기다린다. 이 시간이 지나도 종료 신호를 기다리며, 같은 pid가 정상 `stopped`를 쓰고 `Loaded`를 내린 것이 확인되면 한 번만 다시 시도한다. `leaked`이면 같은 explorer에 다시 넣지 않는다.
4. `host-state.json`에 `loaded`를 먼저 쓴다.
5. 공유 메모리 `Local\PillTaskbar.Config.<pid>`(`addon::Config`)를 만들고, 이벤트 `Loaded`, `Unload`, `Unloaded`(모두 수동 재설정)를 만든다.
6. 실행용 복사본의 `PillTaskbarRuntime.dll`을 호스트에 올려 `PillTaskbarHookProc` 주소를 얻고, `SetWindowsHookExW(WH_GETMESSAGE, …, 작업표시줄 스레드)`, `PostMessage(Shell_TrayWnd, WM_NULL)`. 런타임이 `Loaded`를 켜면(10초 안, 0.5초마다 `WM_NULL`을 다시 보냄) 훅을 푼다. 10초가 지나 훅을 푼 뒤에 `Loaded`가 켜져 있으면 들어온 것으로 이어 가고, 꺼져 있으면 `Unload`를 켜 두어 그 뒤에 도착한 런타임이 바로 내리게 한다. 훅을 푼 뒤에도 `Loaded`와 `Unloaded`가 모두 꺼진 채 30초가 더 지나면 한 번만 다시 시작한다. 또 같은 시간 안에 시작하지 못하면 1로 끝난다. 실제로 시작한 런타임의 종료를 기다리는 동안에는 이 시간 제한을 쓰지 않는다.
7. 런타임: 훅 프로시저가 처음 불리면 공유 메모리를 복사하고, 자기 모듈에 참조를 하나 더 잡고(`GetModuleHandleEx`), 제어 스레드를 만든다. `Config`의 크기·`kProtocol`·`hookProtocol`·버전 중 하나라도 다르면 `dataDir`까지만 읽어 `refused`/`protocol`을 알린다(`dataDir`까지의 필드는 버전이 바뀌어도 자리를 지킨다). 제어 스레드는 런타임 뮤텍스를 5초까지 기다려 얻고(못 얻으면 아무것도 쓰지 않고 끝남), `starting`을 쓴 뒤 `Loaded`를 켠다. 그다음 거절 사유를 본다: 이 이미지가 앞서 모드를 남겼거나 다른 `PillTaskbarRuntime.dll`이 올라 있으면 `restart`, Windhawk판 모드가 있으면 `windhawk`. 거절이 아니면 데이터 폴더 감시를 먼저 시작하고 `values.json`을 읽은 뒤 모드 DLL을 올린다(`Wh_ModInit`, 훅 일괄 적용, `Wh_ModAfterInit`). 훅 일괄 적용이 실패하면 `Wh_ModAfterInit`을 부르지 않고 `Wh_ModAfterInit`이 예외로 끝날 때처럼 `Wh_ModUninit`으로 내린 뒤 `initFailed`/`init`이다. 결과는 `runtime-state.json`에 쓴다.
8. 호스트는 `runtime-state.json`이 `running`이 되면 `phase: running`. 호환 모드에서 호스트는 아일랜드를 위해 자동 숨김을 임시로 켤 수 있다. 변경을 요청하기 전에 이전 설정을 기록하고, 호스트가 종료될 때 원래대로 되돌린다. 레지스트리에 새 로그인 설정은 쓰지 않는다. `initFailed`의 이유가 `symbols`면 1절에 따라 11 또는 14로 끝난다. 그 밖의 초기화 오류는 내리고 1초 뒤 한 번 다시 시도한다. `refused`면 내리고 `windhawk`는 12, `restart`는 explorer 교체 대기, 그 밖은 1로 끝난다.

같은 explorer에 같은 경로의 런타임을 다시 넣으면 훅 프로시저가 이미 올라 있는 이미지에서 다시 불린다. 제어 스레드가 끝날 때 시작 표시를 지우므로 그 이미지도 처음부터 다시 시작한다(앞서 모드를 남긴 이미지면 `restart`로 거절).

### 지키기

- 호스트는 explorer 프로세스, Bloom 프로세스, `Stop` 이벤트, 창 메시지(`TaskbarCreated`, `WM_COPYDATA`)를 함께 기다린다. 런타임이 들어 있는 동안에는 데이터 폴더의 변경 알림(`FindFirstChangeNotificationW`, 파일 이름과 마지막 쓰기)과 Windhawk 모드 키의 레지스트리 알림(`RegNotifyChangeKeyValue`)도 함께 기다린다. 복구할 것이 없으면 복구용 타이머도 없다.
- `TaskbarCreated`, 디스플레이 변경, 태블릿 모드 전환, 절전 복귀 알림은 350ms 동안 모아서 창을 다시 확인한다. 창이 없으면 1초 뒤 한 번 더 본다. 소유 프로세스가 바뀌면 이전 런타임을 내리고 새 대상부터 찾는다. 같은 프로세스에서 작업표시줄 창이나 XAML 아일랜드 창이 바뀐 때만 `rebuild`를 보내 기존 설정 적용 경로로 새 XAML 트리에 다시 붙인다. 기호 작업 중 explorer가 바뀌면 이전의 정식 오프셋과 새 빌드가 같은지 확인해 먼저 붙일 수 있다. 임시 오프셋이나 바뀐 빌드는 작업이 끝나기를 기다린다.
- 두 알림 가운데 하나가 오면(런타임을 넣은 직후에도 한 번) `runtime-state.json`을 다시 읽어 `degraded`를 맞추고 코드 12의 규칙을 다시 본다. 알림으로 한 번 본 뒤 1초(`kWatchQuietMs`) 동안은 두 알림을 기다리지 않아, 잇따른 변경은 그 뒤에 한 번만 더 본다. 레지스트리 알림은 `HKLM\SOFTWARE\Windhawk\Engine\Mods` 아래 전체(모드 키와 그 값)에 걸고, 그 키가 없으면 있는 가장 가까운 위 키(`Engine`, `Windhawk`, `SOFTWARE`)에 하위 키가 생기거나 없어지는 것만 본다. windhawk.exe가 뜨는 것과 서비스 시작 유형은 알림으로 알 수 없다. 그래서 레지스트리에 같은 모드가 켜져 있는데 Windhawk가 아직 올릴 수 없는 동안(windhawk.exe 없음, 서비스가 자동 아님)에만 5초(`kWindhawkPollMs`)마다 다시 본다. 알림을 걸지 못했을 때도 5초마다 본다. Windhawk에서 모드를 켰거나, Windhawk가 나중에 시작했거나, 서비스가 자동으로 바뀌어 충돌이 되면 내리기(아래)를 하고 12로 끝난다. 그 사이 몇 초는 두 사본이 같이 걸려 있을 수 있다.
- explorer가 끝나면 종료 코드(상위 비트 `0xC…`)와 응용 프로그램 로그 이벤트 1000(그 pid)으로 충돌인지 본다. 이벤트의 오류 모듈이 애드온의 DLL(런타임, 모드, 다시 올리기 복사본 `<이름>.r<숫자>.dll`)이면 넣은 뒤 지난 시간과 상관없이 세고, 다른 모듈이거나 모듈을 모르면 마지막으로 그룹을 추가하거나 주입한 뒤 5분 안의 충돌만 센다. 오류 모듈과 오프셋은 `host.log`에 남긴다. 마지막으로 붙인 뒤 5분 안의 `ERROR_RESTART_APPLICATION`(`0x5BB`)도 센다. 이벤트가 아직 없으면 다음에 넣기 전에 한 번 더 찾는다.
- 보기와 트레이가 한 DLL에 있으면 오류 위치가 포함된 함수의 시작 주소를 같은 빌드의 예외 처리 표와 오프셋 표에서 찾아 소유 그룹을 구분한다. 양쪽 함수가 같은 주소를 쓰거나 위치를 모르면 한쪽으로 단정하지 않는다. 단, 최초 주입 뒤 5분이 지나 한 그룹만 새로 붙였다면 그 그룹을 먼저 제외해 본다.
- Windows DLL에서 난 오류도 애드온이 원인일 수 있다. 첫 충돌 때 보기나 트레이로 좁혀지면 그 그룹만 10분 동안 빼고 한 번 다시 붙인다. 두 번째 충돌도 같은 그룹을 켠 상태에서 그 그룹으로 좁혀지면 해당 그룹을 계속 끈다. 원인을 좁힐 수 없거나 뺀 상태에서도 충돌하면 두 번째에 `safeMode`를 켜고 10으로 끝낸다. 계속 끈 뒤 남은 기능이 한 시간 안에 또 충돌해도 10으로 끝낸다.
- 첫 충돌 기록은 해당 그룹을 켠 채 1시간 동안 충돌 없이 실행했을 때만 푼다. 10분 기록 정리, 호스트 재시작, 기능을 끈 시간으로는 풀지 않는다. 두 번째 충돌로 끈 기능은 `--reset-safe-mode`를 받거나 애드온 버전 또는 그 그룹의 DLL 키가 바뀌면 푼다. 다른 기능이 한 시간 동안 정상 실행되면 그 기능의 충돌 횟수만 초기화한다. 첫 충돌이 남아 있을 때만 호스트의 기존 대기에 한 시간째 만료 시각을 넣고, 그때까지 살아 있는 프로세스의 결과를 저장한다. 정상 종료 없이 컴퓨터를 꺼도 다음 실행까지 기록을 불필요하게 넘기지 않는다.
- 첫 충돌 뒤 새 작업표시줄이 뜨면 1초 기다린다. 이 시간은 아래 준비 시간과 겹친다. 새 explorer에는 작업표시줄에 XAML 아일랜드 창(`Windows.UI.Composition.DesktopWindowContentBridge`)이 생기고 프로세스가 3초 넘게 지났을 때 넣는다. 아일랜드 창이 15초 안에 생기지 않으면 그때 넣고, 프로세스 나이를 못 읽으면 바로 넣는다. 기다리는 동안에도 250ms마다 다시 보며 다른 이벤트를 받는다.
- Bloom 프로세스가 끝나면 10초 기다린다. 그 사이 새 Bloom이 `--serve`를 넘기면 그 pid로 바꿔 이어 간다. 10초가 지나면 내리고 0으로 끝난다.

### 내리기

1. 호스트가 `Local\PillTaskbar.Unload.<pid>`를 켠다.
2. 런타임 제어 스레드: `Wh_ModBeforeUninit`, 모든 훅 끄기(실패하면 한 번 더), `Wh_ModUninit`, 모드 객체 기다리기, 스레드 기다리기, 훅 지우기(실패하면 한 번 더), 모드 DLL `FreeLibrary`(이미지가 실제로 내려가기를 1초까지 봄), MinHook 정리, `runtime-state: stopped`, 로그 닫기, `Loaded` 끄기, 런타임 뮤텍스 놓기, `Unloaded` 켜기, `FreeLibraryAndExitThread`.
   - 모드 객체 기다리기: 모드 DLL이 C++/WinRT로 만든 객체(대리자, `implements<>` 객체, `IAsync*` 코루틴)의 수를 `PillAddonCallbacks::liveObjects`(C++/WinRT 모듈 잠금)로 10 ms마다 읽어 0이 되기를 기다린다. XAML은 트리에서 뺀 요소와 모드가 단 처리기를 패널의 내리기 전환이 끝날 때까지 쥐고 있다가(`AddDeleteThemeTransition`은 0.45초) 그 vtable로 `Release`를 부른다. 0이면 기다리지 않는다. 작업표시줄 스레드의 응답 여부와 관계없이 내리기 기한까지 객체가 남아 있으면 나중에 `Release`가 올 수 있으므로 이미지를 남긴다(아래 누수). `fire_and_forget` 코루틴과 스레드풀 대기자(`resume_background`, `resume_after`, `resume_on_signal`)는 이 수에 들지 않으므로 모드가 `Wh_ModUninit` 안에서 끝내야 한다.
   - 스레드 기다리기: 다른 스레드를 하나씩 잠깐 멈춰 레지스터와 스택(RSP부터 최대 1 MB)을 복사하고 바로 다시 돌린 뒤, RIP나 스택 값 가운데 모드 DLL의 코드 구역이나 MinHook 트램펄린 칸을 가리키면서 바로 앞 바이트가 호출 명령(`E8 rel32`, `FF /2`)인 것이 있는지 본다. 있으면 400 ms마다 다시 본다. 멈춘 동안에는 시스템 호출만 하고 할당이나 잠금은 하지 않는다. 오래된 스택 값이 우연히 맞으면 더 기다릴 뿐이다.
   - 스레드 멈춤 뮤텍스: 다른 스레드를 멈추는 일(스레드 기다리기의 한 바퀴, 훅을 켜거나 끄는 MinHook 호출: 일괄 적용, 모두 끄기, 켜졌을 수 있는 훅 지우기)은 `Local\Bloom.Addon.Suspend.<pid>`를 잡은 동안에만 한다. 모든 애드온의 런타임이 같은 이름이라, 두 런타임이 동시에 서로의 스레드를 멈춰 둘 다 멈춘 채 남는 일(Bloom이 끝날 때 모든 애드온이 함께 내려감)이 없다. 모드 코드나 기다림 동안에는 잡지 않는다. 주인이 죽어 버려진 뮤텍스는 얻은 것으로 친다. 일괄 적용 때는 2초 안에 얻지 못하면 실패한다(대기열은 그대로). 내릴 때는 다른 런타임이 뮤텍스를 놓기를 내리기 기한에서 최대 150초까지 더 기다릴 수 있다. 그래도 훅을 끄지 못하면 아래 누수로 간다. 이 유예 시간은 모드 안에 있는 스레드가 나올 때까지 기다리는 시간을 늘리지는 않는다.
   - 시간: `Unload`를 본 때부터 모드 콜백, 모드 객체 기다리기, 스레드 기다리기를 합쳐 8초(`kRuntimeUnloadMs`), 이미지가 내려가기를 보는 데 1초(`kRuntimeUnmapMs`)까지 쓴다. `values.json`의 `$unloadWaitMs`(시험용)는 이 8초를 줄이기만 한다.
   - `Wh_ModBeforeUninit`이나 `Wh_ModUninit`에서 예외가 나거나 기한 안에 모드 객체나 스레드가 빠지지 않거나 훅을 끄거나 지울 수 없으면 모드 DLL `FreeLibrary`도 MinHook 정리도 하지 않고 이미지를 남긴다(충돌보다 누수). `runtime-state`는 `stopped`/`leaked`이고, 그 explorer에는 다시 시작할 때까지 모드를 올리지 않는다. 설정 변경으로 다시 올리다 이렇게 되면 `refused`/`restart`로 남는다.
   - `refused`나 시작 때의 `initFailed`로 기다리던 런타임은 상태를 덮지 않고 끝난다.
3. 호스트는 `Unloaded`를 10초(`kUnloadWaitMs`)까지 기다린다. 런타임 쪽 예산(8초 + 1초)은 이보다 짧다. 다만 모드 자체의 `Wh_ModUninit`이 그보다 오래 걸리면 넘길 수 있다. 안 오면 explorer를 건드리지 않고 `reason: unloadTimeout`을 남긴다.
4. Bloom은 끌 때 `Stop`을 켜고 호스트가 끝나기를 12초까지 기다린 뒤에야 프로세스를 죽인다(호스트가 explorer를 10초 기다리므로). 그래서 호스트는 ShellHost에도 런타임이 있으면 두 `Unload`를 먼저 다 켜고 둘을 합쳐 10초 안에서 기다린다.

### ShellHost

빠른 설정(Win+A)은 ShellHost.exe가 자기 창(`ControlCenterWindow`)을 스스로 놓는다. 그래서 모드의 패널 부분(`panels`)이 그 안에서 돈다. 모드는 `Wh_ModInit`에서 실행 파일 이름이 `ShellHost.exe`이면 `SetWindowPos` 훅만 걸고 다른 기능은 하나도 켜지 않는다. 알림 센터·달력(ShellExperienceHost.exe, AppContainer)은 explorer가 창을 놓고 클로킹을 푸므로 explorer 안의 모드가 맡고, 그 프로세스에는 넣지 않는다.

ShellHost에는 `ADDON_TARGETS`에 `ShellHost.exe`를 적은 애드온(PillTaskbar)만 넣는다. 그 안의 런타임은 모드 전체를 한 번 더 올리므로, 거기서 할 일이 없는 애드온이 들어가면 키보드 훅이나 장치 작업이 두 벌이 된다. 아래 단계는 그런 애드온에만 해당한다.

1. explorer의 런타임이 `running`이 되면 호스트가 `System32\ShellHost.exe`의 최상위 창 하나를 찾는다. 아직 없으면 5초, 10초, 20초 뒤에 다시 찾고 그 뒤로는 60초마다 찾는다(ShellHost.exe가 없는 Windows 빌드에서는 1분에 한 번). 새 explorer에 런타임을 넣으면 5초부터 다시 센다. ShellHost는 보통 무결성(AppContainer 아님)이고 서명·확장 지점 완화가 꺼져 있어 explorer와 같은 길로 넣는다.
2. 넣기 3–7과 같다. 이름은 ShellHost pid로 만든 `Config`, `Loaded`, `Unload`, `Unloaded`, 런타임 뮤텍스이고, `Config.flags`에 `kConfigPanel`(2)을 더한다. 훅은 그 창의 스레드에 걸고 `WM_NULL`도 그 창에 보낸다. 런타임은 이 표시를 보고 `runtime-panel-state.json`과 `runtime-panel.log`에 쓴다. Bloom은 이 둘을 읽지 않는다.
3. 이미 `Loaded`가 켜져 있으면 `runtime-panel-state.json`의 버전이 같고 살아 있을 때 이어받고, 아니면 먼저 내린다.
4. 15초 안에 `running`·`off`·`reloading`이 되지 않거나 `initFailed`·`refused`이면 내린다. 이때나 훅을 걸지 못했을 때 같은 ShellHost에는 다시 넣지 않고 프로세스 교체를 기다린다. explorer 쪽과 종료 코드는 그대로다.
5. ShellHost가 끝나면 바로 다시 찾고, 아직 없으면 1의 간격(5초, 10초, 20초, 그 뒤 60초마다)으로 찾아 다시 뜬 것을 보면 넣는다. 애드온 DLL 오류라면 즉시 패널만 끈다. 그 밖의 충돌은 런타임을 넣은 뒤 5분 이내에 일어난 것만 센다. 첫 충돌은 10분 뒤 한 번 다시 시도하고, 한 시간의 정상 실행 없이 두 번째로 충돌하면 패널을 끈다. 호스트를 다시 시작해도 횟수는 남고 `--reset-safe-mode`로 지운다.
6. 호스트가 끝날 때(어느 길이든) ShellHost의 런타임도 내리기 1–3으로 내린다. 멈춤 요청, Bloom이 돌아오지 않음, Windhawk 충돌로 끝날 때는 explorer의 것과 함께 요청하고 한 10초 안에서 기다린다(내리기 4). explorer가 끝나도 ShellHost 쪽은 그대로 둔다(창 속성이 없으면 패널은 Windows 자리에 열린다).

`--mod none`(런타임만 넣는 시험)이면 ShellHost에는 넣지 않는다. 설정을 꺼도 런타임과 훅은 남고, 훅은 아무것도 바꾸지 않는다(`Wh_ModSettingsChanged`가 다시 올리지 않고 값만 바꾼다).

### 설정 바꾸기

Bloom이 `values.json`을 바꾸면 런타임이 데이터 폴더를 `ReadDirectoryChangesW`로 보다가 다시 읽고 제어 스레드에서 `Wh_ModSettingsChanged`를 부른다. `bReload`가 참이면 모드 DLL만 내렸다 올린다(다시 넣지 않음, 내리기 2와 같은 기다림과 예산). 호스트를 거치지 않는다.

- 감시는 처음 읽기 전에 시작하므로 모드를 올리는 동안 바뀐 값도 놓치지 않는다.
- `values.json`이 바뀌면 설정을 다시 읽는다. 같은 폴더의 `prefs.json`이 바뀌면 제어 스레드에서 `Bloom_PrefsChanged`를 부른다. 밝기와 메모리 정리가 이 알림을 받아 작업표시줄 스레드에서 파일 시각을 확인한다. 두 파일이 한꺼번에 바뀌면 둘 다 처리한다. 로그와 상태 파일 쓰기는 스레드를 깨우기만 한다.
- 파일이 없거나 폴더가 없으면 모든 키가 기본값이다. 파일은 있는데 읽지 못하면(공유 위반이 재시도 뒤에도 계속, 짧게 읽힘, 16 MB 초과) 이전 값을 그대로 두고 1초마다 10번까지 다시 읽는다.
- 폴더를 볼 수 없으면(폴더 없음, 이벤트를 만들지 못함, `ReadDirectoryChangesW` 실패) 핸들을 닫고 5초마다 다시 열어 보며 그동안 5초마다 파일을 읽는다.

## 5. 작업표시줄 상태와 폴더 명령

모드가 Windhawk판이든 애드온판이든 같은 소스로 돈다. 폴더 위치는 `%LOCALAPPDATA%\Bloom\addons\pill-taskbar\`(이하 `<data>`)로 고정한다. `%LOCALAPPDATA%\Bloom`이 없으면(이 PC에 Bloom이 없음) 모드는 아무것도 만들지 않는다. `--data`로 띄운 Bloom은 그 폴더 안의 `local`을 보므로 실제 explorer와 닿지 않는다.

### `state.json` (모드가 씀, Bloom이 읽음)

고정이나 폴더 내용이 바뀔 때만 다시 쓴다(내용이 같으면 쓰지 않음). 임시 파일 후 이름 바꾸기.

```json
{ "v": 1, "pid": 1234, "writtenAt": "2026-01-01T00:00:00Z",
  "folders": { "enabled": true, "path": "C:\Users\you\TaskbarFolders" },
  "pinned": [
    { "kind": "app", "name": "Chrome", "path": "C:\...\User Pinned\TaskBar\Google Chrome.lnk", "appId": "Chrome" },
    { "kind": "folder", "name": "Work" },
    { "kind": "running" } ],
  "items": {
    "Work": { "icon": { "kind": "auto" },
              "apps": [ { "file": "Code.lnk", "name": "Visual Studio Code", "path": "C:\Users\you\TaskbarFolders\Work\Code.lnk", "appId": "Microsoft.VisualStudioCode" } ] } },
  "running": { "enabled": true, "name": "실행 중",
               "apps": [ { "name": "Explorer", "appId": "Microsoft.Windows.Explorer", "path": "", "program": "C:\Windows\explorer.exe" } ] } }
```

- `pinned`: 작업표시줄 고정 순서. `kind`는 `app`(폴더 밖 고정 앱), `folder`(폴더 하나, `name`은 폴더 이름), `running`(실행 중 자동 폴더 자리, 켜져 있을 때만).
- `items`: 폴더마다 `icon`(`auto` = 앱 모음 미리보기, `file` = `path`와 `index`)과 안의 앱(`.order` 순서). `path`는 Bloom이 아이콘을 뽑을 때 쓰는 바로 가기 파일 경로다.
- `running`: 실행 중 폴더 설정(`folders.autoRunning`, `folders.runningName`)과 지금 든 앱.
- `running`의 앱에 있는 `program`(선택, 독립 작업 표시줄만 씀): 그 앱 창의 실행 파일. 폴더 페이지가 누르기 전에 이름과 그림을 미리 읽을 때 쓰고, Bloom은 읽지 않는다.
- `pid`는 explorer pid, `writtenAt`은 UTC.

### 명령 `inbox\<id>.json` (Bloom이 씀) → 결과 `outbox\<id>.json` (모드가 씀)

`<id>`는 Bloom이 만드는 단조 증가 문자열(예 `20260101T000000123-0001`)이고 모드는 이름 순서로 하나씩 처리한다. 모드는 처리한 inbox 파일을 지우고 결과를 쓴다. Bloom은 읽은 outbox 파일을 지운다. 5초 안에 결과가 없으면 Bloom은 편집 칸을 읽기 전용으로 두고 이유를 한 줄로 보인다.

```json
{ "id": "20260101T000000123-0001", "cmd": "create", "args": { "name": "Work", "apps": ["C:\...\Code.lnk"] } }
{ "id": "20260101T000000123-0001", "ok": false, "error": "exists", "at": "2026-01-01T00:00:00Z" }
```

| `cmd` | `args` | 모드가 하는 일 |
|---|---|---|
| `create` | `name`, `apps[]`(바로 가기 경로) | 하위 폴더, 바로 가기 복사, `.order`, 폴더를 작업표시줄 끝에 고정, 폴더로 들어간 고정 앱의 고정 풀기 |
| `rename` | `folder`, `name` | `RenameFolderTo` |
| `icon` | `folder`, `kind: "auto"` | 미리보기 아이콘 다시 만들기 |
| `icon` | `folder`, `kind: "file"`, `path`, `index` | `.pins\.icons\<폴더>.<hash>.ico`로 복사(`.ico`가 아니면 그대로 경로)하고 `SetFolderIcon` |
| `icon` | `folder`, `kind: "themed"`, `dark`, `light`(`.ico` 경로 둘: 어두운 작업표시줄용, 밝은 작업표시줄용) | `.pins\.icons\<폴더>.<hash>.dark.ico`·`.light.ico`로 복사하고 지금 테마 쪽을 `SetFolderIcon`. 설정이 바뀔 때와 시작할 때 `<이름>.dark.ico`·`<이름>.light.ico` 쌍인 폴더 아이콘은 테마 쪽 파일로 바뀜(`RethemeIcons`) |
| `add` | `folder`, `app`(바로 가기 경로) | 바로 가기 복사, 순서 끝, 그 앱이 고정돼 있었으면 고정 풀기 |
| `takeOut` | `folder`, `item`(파일 이름) | `TakeOut`(폴더 옆에 고정) |
| `order` | `folder`, `names[]`(파일 이름) | `.order` 쓰기 |
| `dissolve` | `folder` | `DissolveFolder`(폴더는 휴지통) |
| `delete` | `folder` | `DeleteFolder`(앱을 다시 고정하지 않고 폴더째 빼고, 폴더는 휴지통) |
| `chat` | `source`(`claude` 또는 `codex`), `session`(그 세션 기록의 id: 영숫자, `-`, `_`, 100자까지) | 사용량 막대의 상세를 주 작업표시줄에 열고(열려 있으면 그대로) 그 세션의 채팅 패널을 연다. 그 세션이 최근 6개 밖이어도 하루 안에 쓴 기록이면 목록에 넣는다. 폴더 기능이 꺼져 있어도 받는다. `ok`는 여는 일을 작업표시줄에 맡겼다는 뜻이다. Bloom은 보내기 전에 탐색기가 앞으로 나올 수 있게 한다(`AllowSetForegroundWindow`). |

구현 규칙:

- `pinned`와 `items`에는 작업표시줄에 고정된 폴더만 나온다. 디스크에만 있는 폴더를 가리키는 명령은 `noFolder`.
- 폴더 기능이 꺼져 있어도 `state.json`은 쓴다(`folders.enabled: false`, 고정 항목은 모두 `app`).
- 모드는 작업표시줄 고정·풀기·순서 변경을 `HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Taskband` 알림으로도 잡아 다시 쓴다. 탐색기에서 폴더 안 파일을 직접 고친 것은 보지 않는다.
- 실행 중 폴더의 창이 닫힌 것은 다음 쓰기 때 빠진다.
- 대소문자만 바꾸는 `rename`은 `failed`.
- `create`는 앱이 하나 이상이어야 하고, 없는 앱이 섞이면 아무것도 만들지 않고 `notFound`. `order`의 모르는 이름은 `notFound`, 중복은 `badArgs`, 빠진 항목은 원래 순서대로 뒤에 붙는다.
- `%LOCALAPPDATA%\Bloom`은 모드가 올라올 때 한 번만 본다.

`error` 값: `foldersOff`(폴더 기능 꺼짐), `noFolder`, `exists`, `badName`, `notFound`(앱이나 항목 없음), `badArgs`, `failed`, `chatOff`(`chat`: 사용량 막대, 그 세션 목록, 채팅 패널 중 꺼진 것이 있음). 명령이 끝나면 모드는 `state.json`을 다시 쓴다. `.png` 아이콘은 Bloom이 `.ico`로 바꿔 넘긴다.

### `prefs.json`

```json
{ "islandPositions": { "DEL41D9_5_1a2b3c_0_UID4352": { "name": "DEL41D9 2560×1440", "x": 500, "y": 500 } },
  "taskbarEdges": { "DEL41D9_5_1a2b3c_0_UID4352": { "name": "DEL41D9 2560×1440", "edge": 0 } },
  "perMonitorEdges": true }
```

- `islandPositions`: 모니터마다 숨김 아일랜드가 가장자리의 어디에 있는지. `x`는 위·아래 가장자리에서 0(왼쪽 끝)~1000(오른쪽 끝), `y`는 왼쪽·오른쪽 가장자리에서 0(위 끝)~1000(아래 끝), 둘 다 500이 가운데. 없는 필드는 500으로 본다. 키는 모니터 장치 경로의 하드웨어·인스턴스 부분(영숫자와 `-`, 나머지는 `_`), `name`은 Bloom이 보이는 이름.
- 모드는 아일랜드를 처음 놓는 모니터를 가운데(500)로 더하고, Ctrl을 누른 채 끌어 놓거나 Ctrl+우클릭으로 가운데로 돌릴 때 그 모니터의 항목을 쓴다(`x`와 `y`를 함께 쓰고, 그 가장자리 쪽 값만 바뀐다). 항목의 다른 필드, 다른 필드와 다른 모니터 항목은 그대로 둔다.
- `taskbarEdges`: 모니터마다 작업표시줄을 둘 가장자리. `edge`는 0(공통 설정 `pill.edge`를 따름), 1(위), 2(아래), 3(왼쪽), 4(오른쪽). 공통 설정이 `windows`이고 `edge`가 0이면 그 모니터는 Windows 설정 위치 그대로다. 키와 `name`은 `islandPositions`와 같다.
- 모드는 작업표시줄이 있는 모니터마다 항목이 없으면 `edge` 0으로 더한다(Windows 자체 위치 기능이 있고 모니터마다의 심볼 세 개, `CSecondaryTray::_LoadSettings`·`CSecondaryTray::_CreateSecondaryTray`·`TaskbarSettings` 생성자를 모두 찾은 빌드에서만). 있는 값과 다른 필드, 다른 항목은 그대로 둔다. Bloom은 있는 항목의 `edge`만 바꾸고 항목을 더하거나 지우지 않는다.
- `perMonitorEdges`: 이 Windows 빌드에서 모니터마다 가장자리를 정할 수 있는지(위 조건). 모드가 `true`나 `false`로 쓰고, 파일의 값과 다를 때만 쓴다. Bloom은 이 값이 `true`이고 `taskbarEdges` 항목이 둘 이상일 때만 모니터별 줄을 보인다. 없으면 `false`로 본다. 이전 빌드에서 남은 항목은 `false`인 동안 아무 일도 하지 않는다.
- 모드는 바뀐 `taskbarEdges`를 다시 읽어 곧바로 작업표시줄들을 옮긴다(주 작업표시줄은 설정 앱의 위치 변경 메시지, 보조는 `TraySettings` 설정 변경). 빠른 설정(ShellHost)은 주 작업표시줄의 가장자리를 읽고, 다른 가장자리의 모니터에서는 그 모니터 작업표시줄 쪽으로 옮겨진다. 탐색기는 그 값을 주 작업표시줄 창 속성 `PillTaskbar.Edge`(가장자리 `ABE_*` + 2, Windows 설정 그대로면 1)로 알린다. 모드가 들어오기 전에 만들어진 보조 작업표시줄의 내용은 주 작업표시줄의 가장자리를 답하므로, 그 모니터의 가장자리가 다르면 모드가 보조 작업표시줄들을 한 번 다시 만든다(다른 디스플레이 표시를 껐다 켤 때처럼 잠깐 사라졌다 나타난다). 보조 작업표시줄은 만들어질 때만 가로나 세로가 정해지므로, 어느 보조 작업표시줄이든 가로(위·아래)와 옆쪽(왼쪽·오른쪽) 사이를 오가면 그때마다 다시 만들고, 모드를 끌 때 Windows 설정 위치와 가로·세로가 다르게 만든 것이 있으면 한 번 더 만든다. 주 작업표시줄은 다시 만들지 않고 그 자리에서 바뀐다.
- 모드는 데이터 폴더의 변경 알림으로 이 파일이 바뀐 것을 보고(자기 쓰기 뒤의 마지막 쓴 시각과 다를 때만) 두 필드를 다시 읽는다. 쓰는 쪽은 늘 파일 전체를 읽어 자기 필드만 바꿔 통째로 쓴다. 모드는 읽기와 쓰기를 한 번에 하고, 읽지 못한 파일은 쓰지 않는다. 마지막으로 쓰거나 본 뒤에 파일이 다른 쪽에서 바뀌었으면 쓴 다음 바뀐 값을 다시 적용한다.

## 6. 설정 스키마 `settings.schema.json`

`tools/make-schema.py --schema`가 모드 YAML, `Clamped` 줄, `tools/names-en.tsv`에서 만든다. 배포 폴더에 들고 `addon.json`의 `"settings"`가 이 파일을 가리킨다.

```json
{ "schema": 1, "groups": [
  { "id": "size", "name": { "ko": "크기", "en": "Size" },
    "items": [
      { "key": "size.enabled", "type": "bool", "default": true, "name": { "ko": "…", "en": "…" }, "about": { "ko": "…", "en": "…" } },
      { "key": "size.iconSize", "type": "int", "default": 32, "min": 8, "max": 128, "name": { … } },
      { "key": "pill.align", "type": "choice", "default": "center",
        "options": [ { "value": "left", "name": { "ko": "…", "en": "…" } } ], "name": { … } },
      { "key": "folders.foldersPath", "type": "text", "default": "%USERPROFILE%\TaskbarFolders", "name": { … } } ] } ] }
```

- 그룹에도 YAML에 `$description`이 있으면 `about`(`{"ko","en"}`)이 붙는다(지금 tray, size, start).
- `key`는 `values.json`과 같은 `그룹.키` 전체 이름. `type`은 `bool`, `int`, `choice`, `text`. `about`은 YAML에 `$description`이 있을 때만.
- 글은 `{"ko","en"}`에 있으면 `"ja"`, `"zh"`(`names-en.tsv`의 셋째, 넷째 칸). 없으면 Bloom이 자기 번역표에서 같은 영어를 찾고, 거기에도 없으면 영어로 보인다. `en`이 빠지면 스크립트가 실패한다.
- 모드 소스의 `==BloomFileSettings==` 블록에 적은 항목(`"file"`, `"field"`가 있는 것, 지금 `pill.monitorEdges`와 `island.positions` records)은 `ADDON_FILE_SETTINGS=1`로 빌드할 때(`make-schema.py --with-files`)만 그 그룹 끝에 붙는다. Bloom이 `values.json`이 아니라 그 파일의 필드를 읽고 쓴다. 그 종류를 모르는 Bloom은 스키마 전체를 버리므로, 그 종류를 읽는 Bloom을 `ADDON_MIN_BLOOM`으로 요구한다. PillTaskbar는 `addon.conf`에서 켜고 Bloom 1.0.0(records를 아는 첫 판)부터 받는다.

### Bloom 화면의 쉬운 말과 그림 `easy`

스키마의 모든 곳에 `easy`를 붙일 수 있다(모두 선택). Bloom 1.4.0부터 설정 › 애드온 페이지가 이것으로 이름과 설명을 바꾸고, 줄을 숨기거나 자세히 아래로 넣고, 선택지를 그림으로 그린다. 애드온만 업데이트해도 화면이 바뀐다. 모르는 칸은 옛 Bloom이 무시하고, 잘못된 `easy`는 그 칸만 버린다(설정 페이지는 그대로). PillTaskbar와 Alt+Tab은 `ADDON_EASY`의 `settings.easy.json`을 `make-schema.py --easy`가 합치고(키·그룹·선택지 id가 스키마에 없으면 실패), 손으로 쓴 스키마(Brightness, KeepAwake, MemoryClean)는 파일 안에 바로 적는다.

| 자리 | `easy`의 칸 |
|---|---|
| 맨 위 | `order`(그룹 순서, 빠진 그룹은 뒤에), `pictures`(페이지 자체 선택지의 그림, `{"size": {"s": 그림}}`. 지금 PillTaskbar `size`, MemoryClean `clean.strength`) |
| 그룹 | `name`, `about`(`""`이면 없음), `folded`(그룹 전체를 자세히 한 줄 아래로) |
| 항목 | `name`, `about`(`""`이면 없음), `when`, `more`(그룹의 자세히 아래로), `minutes`(분을 분·시간으로 입력), `thumb`(스위치 줄 왼쪽 그림, 60 × 36) |
| 선택지 | `name`, `picture`(선택지 그림, 72 × 44. 선택지 4개 이하에 모두 그림이 있으면 그림으로 고름) |

- 글은 스키마의 다른 글과 같이 `{"ko","en","ja","zh"}`.
- Bloom 1.20.0부터 줄에는 `name`만 보이고 `about`은 포인터를 올리면 나온다(찾기에는 늘 걸린다). 그래서 `name`만 읽어도 무엇을 정하는지 알 수 있게 쓴다.
- `when`: `{"key": k}`(스위치 k가 켜졌을 때), `{"key": k, "is": v}`, `{"key": k, "not": v}`. 줄은 그 위 줄 아래로 들여 보이고, 검색에는 늘 걸린다.
- 그림: `{"size": [w, h], "shapes": [...]}`(size는 생략 가능, 도형 64개까지). 도형은 `{"box": [x, y, w, h], "r": 반지름}`(`"corners": "left"`면 왼쪽 모서리만, `"dash": true`면 점선), `{"dot": [cx, cy, r]}`, `{"path": "M …"}`(WPF path 문법), `{"text": "글" 또는 {"ko", …}, "at": [cx, cy], "size": 11, "width": 64, "bold": false}`. 공통 `fill`, `stroke`, `width`(선 굵기), `alpha`(0–1). 색 이름은 `ink`(글자색), `accent`(강조색), `accentInk`(강조색 위 글자), `popup`(창 바탕), `btn`, 아니면 `#RRGGBB`. `fill`과 `stroke`가 둘 다 없으면 `ink`로 채운다. 고르지 않은 선택지는 `ink`가 흐린 글자색, `accent`가 흐린 글자색의 반 진하기, `#RRGGBB`가 조금 흐려진다.

## 7. 사용량 파일에 더하는 필드 (작업표시줄 사용량 막대)

`%LOCALAPPDATA%\Bloom\export\ai-usage.json`(Bloom이 쓰는 파일)에 필드만 더한다. `v`는 1 그대로이고, 모르는 필드는 무시한다. 빠진 필드는 지금 동작 그대로다.

| 필드 | 값 | 뜻 |
|---|---|---|
| `tag` (맨 위) | `none`, `name`, `plan` | 이름표. `name`은 `label`(별칭)이 있으면 그것, 없으면 `name`. `plan`은 `plan`. 비면 그리지 않는다. 길면 모드가 …로 줄인다. 트레이와 숨김 아일랜드에 같이 나온다. 빠지면 `none` |
| `accounts[].bar` | 그 계정 `limits[].key` 하나(예 `5h`, `week`, `fable`) | 작업표시줄에 보일 한도. 빠졌거나 그 key가 없으면 주간, 주간이 없으면 모델 것이 아닌 가장 긴 한도(예 5시간) |
| `accounts[].icon` | 아이콘 파일 절대 경로(`.svg`, `.png`, `.ico`) | 사용자가 설정 › AI 계정에서 고른 로고. 빠지면 `kind`의 첫 글자. 파일이 없거나 못 읽으면 글자 타일(`kind`의 첫 글자, Claude `C`, ChatGPT `G`) |

아이콘 색(원래 색, 단색)은 파일이 아니라 `values.json`의 `usage.logoColor`다. Bloom은 홈 카드와 같은 "아이콘 색" 설정 값을 그 키에도 쓴다. 모드에는 회사 로고가 들어 있지 않다.

## 8. Windows 알림 배너를 Bloom 카드로

Bloom 설정 › 알림 › "Windows 알림"이 켜져 있으면 Bloom은 다른 앱의 Windows 알림 배너 대신 자기 카드를 띄운다. 배너는 explorer 안의 모드가 숨긴다. 알림은 Windows 알림 센터에 그대로 쌓인다.

- 신청: Bloom이 주 작업표시줄 창(`Shell_TrayWnd`)에 창 속성 `Bloom.ToastCards` = Bloom의 메시지 전용 창 핸들을 건다. 끄거나 Bloom이 끝나면 지운다. explorer가 새로 뜨면 속성이 없으므로 Bloom이 4초마다 다시 건다.
- 모드는 그 핸들이 `Bloom.exe` 프로세스의 창일 때만 숨긴다. 창이 없거나(Bloom이 죽음) 다른 프로세스면 배너가 원래대로 뜬다.
- 숨기기: explorer가 배너 창(ShellExperienceHost `ActionCenter` 스레드의 CoreWindow 중 폭이 32px보다 넓고 높이가 작업 영역의 3/4보다 낮은 것. 창 영역은 보지 않는다: 알림 센터가 한 번 열린 뒤에는 배너 창에도 영역이 붙는다)의 가림을 풀려는 `DwmSetWindowAttribute(DWMWA_CLOAK, FALSE)`를 원래 함수로 넘기지 않고 `S_OK`를 돌려준다. 다시 가리는 호출은 그대로 넘긴다. `tray.panelsNearTray`가 켜져 있어야 한다(같은 훅).
- 신호: 숨길 때마다, 그리고 숨긴 배너가 알림이 더 와서 커질 때(`SetWindowPos`) 그 창에 등록 메시지 `PillTaskbar.ToastBanner`(wParam, lParam 0)를 `PostMessage`한다.
- Bloom은 신호 60 ms 뒤 `%LOCALAPPDATA%\Microsoft\Windows\Notifications\wpndatabase.db`를 읽기 전용으로 열어 마지막으로 본 `Notification.Id` 뒤의 `toast` 행을 카드로 띄운다(Bloom이 이미 알리는 Claude · Codex 앱의 알림은 빼고, 그것들은 알림 센터에만 남는다). 카드를 누르면 `ms-actioncenter:`로 알림 센터를 연다.

## 9. 작업표시줄 꾸미기 (편집 화면)

Bloom의 작업표시줄 꾸미기는 실제 작업표시줄(또는 숨김 아일랜드) 위에 자기 창을 겹쳐 테두리를 그리고 고친다. 모드가 하는 일은 셋뿐이다: 부분마다 자리를 알리기, 그동안 작업표시줄을 나온 채로 두기, 폴더 메뉴의 "작업 표시줄 꾸미기" 줄(`Bloom.exe --settings --settings-page taskbar-edit`). 설정을 바꾸는 것은 지금처럼 `values.json`이다.

- 신청: Bloom이 메모리 `Local\Bloom.TaskbarEdit.<자기 창 핸들, 10진수>`(64 KB)를 만들고, 고칠 작업표시줄 창(`Shell_TrayWnd`나 `Shell_SecondaryTrayWnd`)에 등록 메시지 `Bloom.TaskbarEdit`를 `PostMessage`한다. wParam은 그 창, lParam은 `1` 작업표시줄, `2` 아일랜드, `0` 끝. 한 번에 하나만이고, 새 신청은 앞의 것을 끝낸다. `Bloom.exe` 프로세스의 창이 아니거나 메모리를 열 수 없으면 듣지 않고 앞의 것을 그대로 둔다.
- 알림: 모드가 메모리에 쓰고 그 창에 등록 메시지 `PillTaskbar.EditParts`(wParam은 `turn`)를 보낸다. 자리가 바뀔 때마다 다시 보낸다. wParam이 `0`이면 더 오지 않는다. 이때 lParam이 `0`이면 모드가 내려갔거나 작업표시줄 창이 없어진 것이라 다시 신청해도 되고, `1`이면 다른 Bloom이 신청한 것이라 다시 신청하지 않는다.
- 메모리: `LONG turn`(쓰는 동안 홀수), `UINT32 bytes`, UTF-8 JSON. 읽기 전후의 `turn`이 같고 짝수일 때만 쓴다.
- 끝: lParam `0`, 신청한 창이 없어짐(Bloom이 죽어도 0.3초 안), 작업표시줄 창이 없어짐, 모드가 내려감. 끝나면 자동 숨김이 바로 다시 돈다. 설정이 바뀌어 기능이 내렸다 다시 붙는 동안은 끝나지 않는다.
- `1`인 동안 작업표시줄은 나와 있고(숨는 타이머를 건너뛰고, 그래도 들어가면 세 번까지 꺼낸다) 화면을 채운 창보다 위에 있다. 전체 화면을 독점한 게임 위로는 올라오지 않는다. `2`인 동안 작업표시줄이 나오지 않게 하는 것은 Bloom 창의 창 속성 `PillTaskbar.HoldReveal`이다.

```json
{
  "mode": 1, "there": true, "edge": 1, "dpi": 96,
  "taskbar": [0, 0, 2560, 56],
  "parts": [
    { "id": "bar", "rect": [717, 2, 1853, 54] },
    { "id": "folder", "name": "Work", "rect": [775, 3, 821, 53] }
  ]
}
```

`there`는 작업표시줄(또는 아일랜드)이 지금 나와 있는지, `edge`는 `1` 위, `2` 아래, `3` 왼쪽, `4` 오른쪽. 자리는 모두 화면 픽셀 `[왼쪽, 위, 오른쪽, 아래]`.

| `id` | 무엇 |
|---|---|
| `bar` | 알약. 알약을 끈 작업표시줄은 창 전체 |
| `start`, `clock`, `media`, `usage` | 시작 단추, 시계, 곡, AI 사용량 |
| `folder`, `running`, `app` | 폴더(`name`은 폴더 이름), 실행 중 폴더, 폴더에 없는 앱(`name`은 앱 ID) |
| `tray.more`, `tray.app` | 숨은 아이콘 보기 단추, 다른 프로그램의 아이콘(`name`은 그 아이콘의 이름) |
| `tray.volume`, `tray.network`, `tray.battery`, `tray.bell`, `tray.copilot`, `tray.language`, `tray.languageExtras`, `tray.other` | Windows의 아이콘. `tray.languageExtras`는 입력 상태(가, A)와 다른 입력 아이콘 |
| `tray.addon` | 다른 애드온의 칸(`name`은 애드온 id, 예 `memory-clean`). 요소 이름이 `BloomAddon.<id>`인 것 |
| `island`, `island.start`, `island.end` | 가운데, 앞, 끝 아일랜드. 그 안의 것은 `clock`, `media`, `usage`, `memory`, `cpu` |

모르는 `id`는 무시한다.

## 10. 상태 칸으로 시스템 패널 열기

작업표시줄의 네트워크·소리·배터리 단추(`ControlCenterButton`)를 왼쪽으로 누르면 Windows의 빠른 설정 대신 Bloom의 시스템 패널이 그 자리에 열리고, 다시 누르면 닫힌다. 오른쪽 클릭, 길게 누르기, 키보드, Win+A는 Windows 그대로다.

- Bloom은 제목이 `Bloom.StatusCell`인 메시지 전용 창을 두고, 시스템 기능이 켜져 있는 동안 그 창에 같은 이름의 창 속성(0이 아닌 값)을 건다.
- 모드는 누른 순간 그 창을 찾는다. 창이나 속성이 없거나, `Bloom.exe`의 창이 아니거나, 멈춘 창이거나, 단추의 자리를 알 수 없으면 누름을 건드리지 않아 Windows의 패널이 열린다. 여기까지 Bloom에 말을 걸지 않으므로 explorer가 기다리는 일이 없다.
- 창이 있으면 누름과 뗌을 삼키고, 단추 위에서 떼면(밖에서 떼면 아무 일도 없다) 작업 스레드에서 `WM_COPYDATA`(`dwData` 1)를 `SendMessageTimeout`으로 보낸다(200 ms). 내용은 24바이트다.

| 자리 | 형 | 뜻 |
|---|---|---|
| 0–15 | `INT32` 넷 | 단추의 왼쪽, 위, 오른쪽, 아래(화면 픽셀). 어느 모니터, 어느 가장자리에서나 같다 |
| 16–19 | `UINT32` | 누른 때(`GetTickCount`) |
| 20–23 | `UINT32` | 이때가 지나면 Windows의 패널이 대신 열린다. 늦게 받은 Bloom은 0을 돌려주고 아무것도 하지 않는다 |

- 답이 1이면 Bloom이 맡았다. Bloom은 먼저 답하고 그다음에 연다. 0이거나 답이 없으면 모드가 `ms-actioncenter:controlcenter`로 Windows의 패널을 연다.
- 패널은 작업표시줄을 누르는 순간 앞자리를 잃고 스스로 숨는다. 그래서 Bloom은 패널이 앞자리를 잃은 때와 누른 때를 견주어, 그 누름 때문에 숨은 것이면 다시 열지 않는다. 고정되어 남아 있으면 닫는다.
- 이 창을 두지 않는 옛 Bloom과 이 메시지를 모르는 옛 애드온에서는 지금처럼 Windows의 패널이 열린다.

### 미니 플레이어 열기

작업표시줄의 곡 창에 있는 "Bloom 미니 플레이어로 열기"도 같은 창으로 보낸다.

- Bloom은 미니 플레이어 기능이 켜져 있는 동안 그 창에 `Bloom.Player` 속성(0이 아닌 값)을 건다. 속성이 없으면 모드는 이 버튼을 보여 주지 않는다.
- 모드는 작업 스레드에서 `WM_COPYDATA`(`dwData` 2, 내용 없음)를 보낸다. Bloom은 1로 답하고 그다음에 연다.
