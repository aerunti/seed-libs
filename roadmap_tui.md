> Proposta de planejamento. Nenhum pacote TUI existe em `seed-libs` hoje.
> Data: 2026-12-16.

# Roadmap TUI — seed-libs

## Referência e motivo

O desenho completo está em `../seed-a/roadmap-tui.md` (note o hífen no nome do
arquivo). Aquela stack foi fechada para **macOS AArch64** no checkout antigo
`seed-a/seed` + `grove/libs`, com Linux e Windows adiados. Ela é referência de
arquitetura e de critérios de aceitação, não de código reaproveitável: as libs
usam a sintaxe antiga e chamam símbolos `seed_runtime_terminal_*` que não
existem no `seed-lang` atual.

Neste workspace, `seed-lang` 0.1.8-alpha expõe apenas `isatty`,
`term_width` (colunas) e `read_password` para terminal. `seed-libs/term` é a
política de CLI/TTY/cor/prompt, e `seed-libs/io` tem event loop Linux com
variante `io_macos.sd`; não há sessão raw, parser de eventos, superfície,
layout, widgets, diff ANSI, nem testes PTY de TUI.

**Objetivo:** dar a Seed um suporte mínimo, testável e honesto a aplicações
full-screen em terminal nos alvos já suportados pelo compilador, sem deixar o
terminal quebrado em caminhos de erro e sem transformar `prompt` em TUI.

## Premissas e limites

- `term` continua sendo a política compartilhada (`isatty`, largura, cor,
  `NO_COLOR`, prompts lineares). TUI é só para aplicações full-screen.
- Nenhum nome novo entra no orçamento da linguagem. Primitivas de sistema
  ficam no runtime do `seed-lang` ou em um adaptador único por alvo; widgets
  nunca chamam `ioctl` ou Console API.
- A linguagem não tem import condicional. Backends por alvo seguem o padrão
  já usado por `io.sd`/`io_macos.sd` (módulo selecionado pelo gate de build)
  ou viram builtins de runtime, como `term_width` e `read_password`.
- Ordem de portabilidade: **Linux x86-64** (referência atual do Core) →
  macOS arm64 → macOS x86-64 → Windows x86-64. Linux arm64, Android e iOS
  ficam fora deste roadmap até haver demanda real.
- Não é meta competir com frameworks grandes: mouse, paste, Unicode perfeito,
  keymaps e IME são extensões controladas, não pré-requisitos do primeiro
  milestone.

## Estado atual

| Área | `seed-libs` hoje | Referência em `seed-a` |
|------|------------------|------------------------|
| Política de terminal | `term`: TTY, largura, cor, prompts, senha sem eco | `grove/libs/terminal` |
| Sessão/PTY | ausente | `grove/libs/pty` |
| Eventos de entrada | ausente | `grove/libs/tui_input` |
| Render/diff ANSI | ausente | `grove/libs/tui_surface`, `vtbuf`, `ansi` |
| Layout/foco/widgets | ausente | `grove/libs/tui_layout`, `tui_widgets` |
| Event loop/estado | ausente | `grove/libs/tui_core` |
| Testes | `term/tests/pty_probe.py` só cobre eco de senha | `grove/libs/tui_test`, app `seed-tui-demo` |
| Declaração de plataforma | `term` já lista 4 alvos no `catalog.json` | `pty`/`tui_core` excluíam Windows e macOS x86-64 |

## F0 — Contrato mínimo de backend

Criar, no runtime do `seed-lang` ou em um módulo `tui_term` por alvo, a
superfície que hoje falta. O contrato deve ser o mesmo em todas as plataformas;
a implementação é que muda.

Operações necessárias:

- abrir/duplicar o terminal controlador e fechar a sessão;
- capturar e restaurar o estado original de forma **idempotente**;
- entrar em modo raw e desligar/religar eco;
- consultar tamanho em **linhas e colunas**;
- esperar entrada com timeout finito (sem busy loop, sem leitura fixa de bytes);
- ler/escrever em descritor com flush em buffer para quadros;
- relatar interrupção/sinal e liberar o guard de restauração;
- ser usado apenas por `pty`/`tui_core`, nunca diretamente por widgets.

Implementação por alvo:

- **Linux x86-64:** `termios` via `ioctl` (`TCGETS`/`TCSETS`), `TIOCGWINSZ`,
  `poll`/`select` com timeout, `signalfd` ou self-pipe + `sigaction`, e guard
  de restauração em sinais fatais. O runtime antigo de Linux tinha stubs para
  interrupção/guard; não reproduzir essa lacuna.
- **macOS arm64/x86-64:** `tcgetattr`/`tcsetattr`/`cfmakeraw`, `ioctl` de
  tamanho, `poll`/`select`/kqueue e self-pipe para sinais. Usar
  `seed-a/seed/compiler/llvm/src/runtime/macos_runtime.c` como referência do
  guard que restaura termios, mostra cursor, sai do alt screen e relança o
  sinal.
- **Windows x86-64:** Console API (`GetConsoleMode`/`SetConsoleMode`,
  `ReadConsoleInputW` para teclado/mouse/resize, `GetConsoleScreenBufferInfo`,
  `WriteConsoleW` ou saída VT com `ENABLE_VIRTUAL_TERMINAL_PROCESSING`,
  `SetConsoleCtrlHandler`). Definir versão mínima de Windows/ConPTY e o
  fallback para console sem VT antes de prometer suporte.

**Pronto quando:** a mesma API passa em teste determinístico de estado/tamanho
e em smoke de PTY/ConPTY no alvo, incluindo restauração após erro e sinal.

## Pacotes a criar em `seed-libs`

| Pacote | Responsabilidade | Primeira fatia |
|--------|------------------|----------------|
| `pty` | sessão de terminal, snapshot/restore, raw, tamanho, wait/read/write | sim |
| `tui_input` | eventos tipados: teclas, Esc com timeout, Ctrl/Alt, resize, mouse, paste | sim |
| `tui_surface` | `Cell`, estilo, clipping, rendering ANSI e diff de células sujas | sim |
| `tui_layout` | `Rect`, constraints, viewport, cadeia de foco | sim (mínimo) |
| `tui_core` | sessão, event loop, `TuiEvent`/`TuiCmd`, `init/update/render` | sim |
| `tui_test` | eventos sintéticos, runner determinístico, snapshots | sim |
| `vtbuf` | consumidor ANSI usado como oráculo dos quadros | sim, ou substituto equivalente |
| `tui_widgets` | lista, tabela, input, textarea, tabs, modal, status bar | depois |
| `ansi` | sequências reutilizáveis | apenas se necessário; `surface` não espalha ANSI |

Dependências esperadas, mantidas no estilo de `seed-libs`:

```text
pty        -> backend de terminal do runtime
tui_input  -> bytes
tui_surface-> term, text
tui_layout -> tipos por valor, sem alocação
tui_core   -> pty, tui_input, tui_surface, tui_layout
tui_test   -> pty, tui_core, tui_surface, vtbuf
tui_widgets-> tui_input, tui_layout, tui_surface, fs
```

`io` é Linux-specific e não deve virar dependência obrigatória do core TUI.
Se o loop precisar de `epoll`/`signalfd`, isso entra como bridge opcional com
fallback documentado.

## Fases

### F0 — Contrato de backend (implementado)

- [x] API única em `pty.sd`: open/size/raw/noecho/restore/wait/read/write.
- [x] Estado opaco em `string` hex (struct não pode conter `bytes`).
- [x] Backend por alvo via target-import: `pty_backend/{linux,macos,windows}.sd`.
- [x] Sem novos builtins nem nomes de linguagem: Linux usa `syscall`, macOS
      usa `extern` libSystem, Windows usa `extern` kernel32.
- [x] Guard de sinais controlados: Linux via `signalfd`; macOS via
      `sigprocmask` + kqueue `EVFILT_SIGNAL`. SIGHUP/SIGINT/SIGABRT/SIGTERM
      viram `TUI_SIGNAL`, o app sai limpo e restaura o terminal. `pty_test.py`
      tem caso de regressão para SIGABRT.
- [ ] SIGSEGV síncrono não pode ser recuperado sem handler nativo no subset
      atual; segue como limite documentado. Guard Windows também falta.

### F1 — Stack mínima em Linux x86-64 (executado)

- [x] `pty`, `tui_input`, `tui_surface`, `tui_core`, `tui_test` e `vtbuf`
      implementados e com testes de pacote.
- [x] Consumidor real: `../seed-apps/seed-editor` (editor nano-like com
      inserção, apagamento, navegação, salvamento e status bar).
- [x] Testes determinísticos de update/render e snapshot ANSI via `vtbuf`.
- [x] Smoke de PTY Linux (`seed-editor/tests/pty_test.py`): tamanho controlado,
      input real, save, saída, sequências de alt screen/cursor e caso de
      SIGTERM com restauração e exit limpo.
- [x] `tui_layout` e `tui_widgets` implementados, testados e integrados ao
      editor: layout vertical header/body/status, status bar via widget e
      overlay de ajuda com Ctrl-G.

**Evidência:** `editor_test` imprime `ok`; `pty_test.py` imprime
`pty_test: ok` com o terminal restaurado.

### F2 — macOS arm64 e x86-64 (cross-compilado; não executado aqui)

- [x] Backend libSystem: `tcgetattr`/`tcsetattr`/`cfmakeraw`/`poll`/stdio.
- [x] `pty_test`, `seed-editor`, `editor_test` compilam para `macos-arm64` e
      `macos-x86-64`.
- [x] `catalog.json` e READMEs declaram as plataformas.
- [x] Rodar `pty_test.py` nativamente no Mac mini (arm64) e no MacBook
      (x86-64): `pty_test: ok` em ambos, incluindo SIGTERM e feature_case.

### F3 — Windows x86-64 (smoke executado no runner real)

- [x] Backend Console API: raw input VT, tamanho via
      `GetConsoleScreenBufferInfo`, saída VT via `WriteFile`.
- [x] `pty_test`, `seed-editor` e `editor_test` compilam para `windows`.
- [ ] Definir e documentar o limite do console sem VT.
- [x] `conpty_test.py` no runner Windows real: `conpty_test: ok`. O harness
      passa pipes herdáveis como std handles; o backend detecta modo pipe e
      usa byte-IO. Ctrl-C/fechamento e restauração no modo console API puro
      seguem sem gate automatizado.

**Pronto quando:** o editor e os testes de sessão passam em Windows nativo e o
catálogo reflete exatamente o que foi verificado.

### F4 — Polish e widgets

- [x] `tui_widgets`: lista scrollável, status bar e help overlay renderizando
      em `Surface`, nunca em strings ANSI.
- [ ] table, tabs, input/textarea e modal (não necessários ao editor).
- [x] Mouse SGR (button/col/row) e bracketed paste (start/text/end) no
      parser; o editor insere eventos de paste e ignora mouse.
- [x] Esc resolvido por timeout no event loop.
- [x] Unicode honesto: largura CJK/emoji, clusters ZWJ/combining e truncamento
      por coluna (`surface_display_width`, `surface_prefix_bytes`).
- [x] Política de cor com os códigos de `term`: never/auto/always, `NO_COLOR`,
      8/256-color SGR, `surface_set_rgb` para truecolor e fallback legível.

## Testes e CI

- Testes de biblioteca seguem o padrão atual: um programa `*_test.sd` que
  imprime `ok`; nada depende de terminal interativo.
- Gates determinísticos cobrem parser de bytes parciais, diff de superfície,
  foco e update com eventos sintéticos.
- `vtbuf` é o oráculo dos quadros ANSI; snapshots de ANSI só onde necessário.
- PTY: Linux e macOS com sessão real, resize, input, sinais e restauração.
  Windows: ConPTY no runner nativo.
- Integrar em `lab.sd` (`linux`, `macmini`, `macbook`, `windows`) e em
  `run-tests.sd`/`run-tests-windows.sd` quando os pacotes existirem.
- Publicar no `catalog.json` o status `experimental` e a lista real de
  `platforms` de cada pacote.

## Riscos a evitar

- Duplicar `prompt` ou fazer ferramentas CLI comuns dependerem de `tui_core`.
- Construir layout/widgets antes de sessão, input e superfície estarem corretos.
- Espalhar ANSI pelos widgets ou medir Unicode com `len`.
- Busy loop por esperar entrada sem timeout, ou não restaurar o terminal em
  caminhos de erro e sinais.
- Achar que compilou em Windows é suporte: sem ConPTY e teste nativo, o backend
  Windows fica marcado como não validado.
- Declarar suporte multiplataforma sem gates verdes em cada alvo da matriz.

## Critério final de "suporte multiplataforma"

Todos os pacotes TUI com testes determinísticos passando; `seed-tui-demo`
funcionando em PTY Linux, macOS arm64/x86-64 e ConPTY Windows; terminal
restaurado após saída normal, erro e sinais; platforms e limitações honestamente
declarados no catálogo e nos READMEs.
