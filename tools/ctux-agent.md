# ClickTerminal의 선택형 에이전트 상태 표시

Windows용 Node.js 18 이상과 공식 훅을 지원하는 로컬 CLI가 필요합니다. 저장소 루트에서 사용할 도구의 명령만 실행하세요.

```powershell
node tools/ctux-agent.cjs install claude
node tools/ctux-agent.cjs install codex
```

실행 중인 CLI를 다시 시작하세요. Codex에서는 `/hooks`에서 추가된 명령을 검토하고 신뢰해야 동작합니다. Claude의 컨텍스트 비율은 ClickTerminal 설정에서 Claude Code Status Line을 켜면 표시됩니다. 이전 버전에서 켜 뒀다면 껐다가 다시 켜서 스크립트를 갱신하세요. 이 설정은 Claude 상태줄을 교체하므로 개인 상태줄을 사용한다면 훅만 설치해도 됩니다.

## 표시 범위

- 두 도구에서 프롬프트를 제출하면 실행 중, 승인 요청이 오면 확인 필요, 해당 작업 결과가 오면 실행 중, 응답이 끝나면 대기, 세션 종료 이벤트가 오면 종료로 표시합니다. [Claude Code 훅](https://code.claude.com/docs/en/hooks)과 [Codex 훅](https://developers.openai.com/codex/hooks/)을 사용합니다.
- Claude의 `AskUserQuestion` 호출도 확인 필요로 표시합니다. 일반 응답에 포함된 질문은 인식하지 않습니다. 권한 처리 후 결과 훅이 없는 경우 다음 프롬프트나 응답 종료 때 표시가 해제됩니다. 강제 종료 시 종료 이벤트가 누락될 수 있습니다.
- 훅은 이벤트가 발생할 때만 Node를 실행합니다. 설치한 사용자 계정의 다른 터미널에서도 훅이 호출됩니다. `WT_SESSION` GUID가 있을 때만 해당 터미널의 상태를 기록하며 한 페인 안에서 동시에 여러 CLI를 실행하면 최근 세션 하나만 추적합니다.
- 상태 파일은 `%USERPROFILE%\AppData\Local\ClickTerminal\agents`에 저장합니다. 도구명, 불투명한 세션·턴·요청 식별자, 상태와 갱신 번호, 선택적으로 Claude의 보고 비율로 계산한 사용량 추정치를 보관합니다. 프롬프트와 응답은 기록하지 않습니다. 세션 종료 시 컨텍스트를 제거하고 다음 세션 시작 시 7일이 지난 상태 파일을 정리합니다.

## 제거 및 복원

```powershell
node tools/ctux-agent.cjs uninstall claude
node tools/ctux-agent.cjs uninstall codex
```

설치 시 기존 `~/.claude/settings.json` 또는 `~/.codex/hooks.json` 옆에 `.ctux-시간값.bak` 백업을 만들고 훅을 병합합니다. `CLAUDE_CONFIG_DIR`과 `CODEX_HOME`이 있으면 각각 그 폴더를 사용합니다. 제거는 설치할 때와 동일한 Node 경로에서 실행하세요. 등록한 명령만 제거하고 이후 변경한 다른 설정은 유지합니다. 원본 서식까지 되돌리려면 이후 변경 사항을 확인하고 해당 백업을 사용하세요. 두 도구가 공유하는 `ctux-agent.cjs` 사본은 제거 후에도 ClickTerminal 폴더에 남습니다.
