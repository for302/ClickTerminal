# ClickTerminal의 선택형 에이전트 상태 표시

Windows용 Node.js 18 이상과 공식 훅을 지원하는 로컬 CLI가 필요합니다. 저장소 루트에서 사용할 도구의 명령만 실행하세요.

```powershell
node tools/ctux-agent.cjs install claude
node tools/ctux-agent.cjs install codex
node tools/ctux-agent.cjs install gemini
```

실행 중인 CLI를 다시 시작하세요. Codex에서는 `/hooks`에서 추가된 명령을 검토하고 신뢰해야 동작합니다. 기존 Claude 상태줄이 단순한 Python 절대 경로 명령이면 설치 시 원래 출력은 유지한 채 사용량을 전달하고 제거 시 원래 명령을 복원합니다. 이 경우 별도의 상태줄 전환은 필요 없습니다. 그 밖의 경우 Claude의 컨텍스트 비율은 ClickTerminal 설정에서 Claude Code Status Line을 켜면 표시됩니다. 이전 버전에서 켜 뒀다면 껐다가 다시 켜서 스크립트를 갱신하세요. 이 설정은 Claude 상태줄을 교체하므로 개인 상태줄을 사용한다면 훅만 설치해도 됩니다.

## v0.066 세션 이름과 창 이동

사이드바와 위치 교환 메뉴에서 Claude Code의 세션 이름, Codex의 저장된 스레드 이름, Gemini CLI의 제목 또는 요약을 표시합니다. Codex와 Gemini에는 위의 세션 훅이 필요합니다. Claude Code는 프로세스 ID와 시작 시각으로도 확인합니다. 이름이 없거나 세션을 확인하지 못하면 기존 표시를 유지합니다. 이름 변경은 약 2초마다 확인합니다.

같은 탭에서 제목 옆 점 6개를 다른 창 위로 끌거나 클릭한 뒤 대상 창을 선택하면 두 창이 자리를 바꿉니다. 확대된 창은 제목을 두 번 클릭해 원래 크기로 복원한 다음 이동하세요.

## v0.061 사이드바

상단에서 프로젝트와 레이아웃을 추가합니다. 레이아웃, 고정된 프로젝트, 일반 프로젝트는 각각 스크롤됩니다. 핀을 해제하면 원래 폴더와 순서로 돌아갑니다. 프로젝트명은 열기 또는 이동, ⋯ 메뉴는 새 터미널, AI 시작·중지, 링크와 설정을 제공합니다.

원형 표시는 컨텍스트 사용률입니다. 하나의 프로젝트에서 여러 AI가 동작하면 가장 높은 사용률을 표시합니다. 마우스를 올리면 페인별 수치를 확인할 수 있습니다. 값이 없으면 –로 표시합니다. 구독 한도와 누적 과금량은 사용하지 않습니다.

- Codex는 훅이 가리킨 JSONL 끝 2 MiB에서 최근 token_count의 last_token_usage.total_tokens와 model_context_window를 읽습니다. PostModelRequest의 응답 토큰 합계가 있으면 해당 요청 기준으로 갱신합니다.
- Claude Code는 상태줄의 context_window.used_percentage와 context_window_size를 사용합니다.
- Gemini CLI는 AfterModel의 usageMetadata와 명시된 한도를 사용합니다. Gemini 2.5 및 3 계열 Flash·Pro는 한도가 없을 때 CLI 기본값 1,048,576을 적용합니다. 다른 모델은 한도 정보가 필요합니다.
- 테스트는 저장소 루트에서 `node tools/ctux-agent.test.cjs`로 실행합니다.

## 표시 범위

- Claude Code와 Codex에서 프롬프트를 제출하면 실행 중, 승인 요청이 오면 확인 필요, 해당 작업 결과가 오면 실행 중, 응답이 끝나면 대기, 세션 종료 이벤트가 오면 종료로 표시합니다. [Claude Code 훅](https://code.claude.com/docs/en/hooks)과 [Codex 훅](https://developers.openai.com/codex/hooks/)을 사용합니다.
- Claude의 `AskUserQuestion` 호출도 확인 필요로 표시합니다. 일반 응답에 포함된 질문은 인식하지 않습니다. 권한 처리 후 결과 훅이 없는 경우 다음 프롬프트나 응답 종료 때 표시가 해제됩니다. 강제 종료 시 종료 이벤트가 누락될 수 있습니다.
- 훅은 이벤트가 발생할 때만 Node를 실행합니다. 설치한 사용자 계정의 다른 터미널에서도 훅이 호출됩니다. `WT_SESSION` GUID가 있을 때만 해당 터미널의 상태를 기록하며 한 페인 안에서 동시에 여러 CLI를 실행하면 최근 세션 하나만 추적합니다.
- 상태 파일은 `%USERPROFILE%\AppData\Local\ClickTerminal\agents`에 저장합니다. 도구명, 불투명한 세션·턴·요청 식별자, 상태와 갱신 번호, 선택적으로 컨텍스트 사용량과 한도를 보관합니다. 프롬프트와 응답은 기록하지 않습니다. 세션 종료 시 컨텍스트를 제거하고 다음 세션 시작 시 7일이 지난 상태 파일을 정리합니다.

## 제거 및 복원

```powershell
node tools/ctux-agent.cjs uninstall claude
node tools/ctux-agent.cjs uninstall codex
node tools/ctux-agent.cjs uninstall gemini
```

설치 시 기존 `~/.claude/settings.json` , `~/.codex/hooks.json`, `~/.gemini/settings.json` 옆에 `.ctux-시간값.bak` 백업을 만들고 훅을 병합합니다. `CLAUDE_CONFIG_DIR`과 `CODEX_HOME`이 있으면 각각 그 폴더를 사용합니다. 제거는 설치할 때와 동일한 Node 경로에서 실행하세요. 등록한 명령만 제거하고 이후 변경한 다른 설정은 유지합니다. 원본 서식까지 되돌리려면 이후 변경 사항을 확인하고 해당 백업을 사용하세요. 세 도구가 공유하는 `ctux-agent.cjs` 사본은 제거 후에도 ClickTerminal 폴더에 남습니다.
