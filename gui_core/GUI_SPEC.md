# GUI genérica — especificação (G0)

Esta é a especificação da camada GUI multiplataforma em Seed. O Sprout é
consumidor/validação, não dono da API. Nenhuma feature de IDE (LSP, Git, SSH,
IA, terminal de produto) entra nestas libs; elas expõem modelo, layout,
renderização, texto, eventos e semântica.

## Camadas

| Camada | Responsabilidade |
|---|---|
| `seed-libs/gui_core` | modelo (`GuiState`), widgets/janelas, eventos, layout, display list, canvas de software, semântica (papéis/ações/estados) e pré-edição IME. Sem FFI, sem janela, sem handles nativos. |
| `seed-libs/gui_text` (contrato futuro) | shaping, runs de estilo, caret/seleção e métricas de linha. Hoje isso vive parcialmente no modelo e nos backends; a fronteira é o contrato, não o C. |
| `seed-libs/gui_platform` | contrato de janela/superfície/texto/foco/DPI/clipboard/dialogs/eventos crus. Backends por alvo apenas traduzem. |

## Regras de fronteira

1. **Seed primeiro.** Pacotes `.sd` são a implementação. Código nativo só pode
   viver dentro do pacote do backend correspondente, como fronteira fina de
   sistema operacional — nunca como lógica de produto nem toolkit paralelo.
2. **Sem callbacks.** Eventos são valores (`GuiEvent`) consumidos por dispatch
   explícito do chamador. A FFI carrega no máximo seis escalares
   int/ponteiro; structs opacos ficam no shim do backend.
3. **Handles são do modelo.** Backends mantêm mapas handle→nativo ao lado do
   estado; o modelo nunca guarda handle de SO.
4. **`sprout_win32.c` está congelado como referência legada.** Ele não é
   backend, não cresce e não define API. O que ele ensinou (RichEdit, UIA,
   TSF, acessibilidade) volta como contrato genérico + backend fino futuro.
5. **Sprout consome, não dirige.** Feature nova de produto só entra depois que
   o contrato genérico correspondente existir e tiver teste headless.

## Layout

Três mecanismos coexistem, em ordem de preferência para código novo:

1. **Stack com constraints** (`gui_core_layout_stack`): filhos visíveis de um
   painel em linha (`GUI_COLUMNS`) ou coluna (`GUI_ROWS`).
   - Por widget: `min_w/min_h`, `pref_w/pref_h` (0 = usar o mínimo),
     `grow_w/grow_h` (peso de sobra) e `shrink` (prioridade; maior encolhe e
     colapsa primeiro).
   - Algoritmo: parte do preferido → encolhe por prioridade até os mínimos →
     colapsa itens de maior `shrink` até caber → distribui a sobra por pesos
     de grow. Filho escondido recebe rect zero e não consome gap.
   - Eixo cruzado: preenche o painel com padding, salvo `pref` no eixo
     cruzado sem grow. Resultado vai para bounds e spec fixa. A configuração
     do stack é persistida no modelo (`GuiState.stacks`) e reaplicada
     automaticamente por `gui_core_window_resize`/`gui_core_layout_apply`
     após o reflow de âncoras, na ordem em que foi registrada — quem chama
     não precisa reaplicar após resize.
2. **Splitter tree** (`gui_core_layout_*`): divisores persistentes do usuário.
   Continua válida para painéis redimensionáveis pelo usuário.
3. **Âncoras legadas** (`gui_core_widget_set_layout`): compatibilidade v0.13
   para widgets fora da árvore. Código novo não deve usá-las para shells.

Invariantes: nenhum filho visível pode sobrepor o irmão no eixo principal;
o editor (ou maior peso de grow) recebe a sobra; colapso é explícito por
prioridade, nunca clipping silencioso de um mínimo.

Interação: `gui_core_stack_boundary` localiza a fronteira entre filhos
vizinhos (tolerância no eixo principal) e `gui_core_stack_resize` move a
fronteira, com clamps pelos mínimos dos dois lados, rejeição quando ambos
crescem e reaplicação automática do stack. Backends usam isso para drag em
Seed em vez de código nativo.

Coordenadas: bounds do modelo são absolutos na janela; ao sincronizar, cada
backend traduz para coordenadas nativas relativas ao pai (subtraindo a origem
do painel). Onde o shim nativo é dono da geometria (Windows), o backend
espelha o tamanho real do painel no modelo antes de calcular o stack. Cache de
reaplicação deve acompanhar largura **e** altura da região, senão um resize só
vertical deixa o stack desatualizado. `gui_layout_refresh(window)` reaplica
todos os stacks do window na ordem de registro (pais antes dos filhos
aninhados), espelhando a geometria nativa de cada container; o poll de eventos
do consumidor deve chamá-lo.

## Renderização

`gui_core_display_list` emite, em ordem de pintura (ordem de criação), uma
linha por widget visível: `draw <id> <kind> <x,y,w,h> bg=… platform=0|1
text=…`. `platform=1` marca vista nativa hospedada (buraco), que o backend
não pinta. O canvas de software (`gui_canvas_*`) é a referência determinística
de rasterização retangular; shaping de texto é responsabilidade do backend
de texto, consumindo os runs do modelo.

## Eventos, texto e semântica

- Eventos 1..9 são entrada/apresentação; 10..65 são comandos de aplicação
  (`gui_core_event_is_input/is_command`). IDs de comando são do consumidor.
- Texto mora no modelo (conteúdo UTF-8, cursor linha/coluna, runs de estilo,
  seleção). IME é pré-edição limitada no modelo (`GUI_IME_PREEDIT_MAX`);
  composição nativa é tradução do backend para esses valores.
- Semântica exposta é a do modelo: papel, label, ações
  (`GUI_SEMANTIC_ACTION_*`), estados (`GUI_SEMANTIC_STATE_*`), relações e
  foco. Backends mapeiam para AT-SPI/NSAccessibility/UIA, nunca inventam
  semântica paralela.

## Fora de escopo

WebView, renderização de jogos, binding de toolkit específico (GTK/AppKit/
WinUI) como modelo de componentes e qualquer serviço de produto. Backend
específico só entra depois que o contrato correspondente existir aqui.

## Portões

- **G0 (esta spec):** camadas, regras de fronteira e algoritmo de stack.
- **G1:** layout por constraints + display list/snapshot determinísticos
  testados headless em várias larguras (900/1010/1011/1100/1320/1920), com
  teste de equivalência entre stacks aninhados e a árvore de splitters do
  shell (incluindo a fronteira de colapso) em `gui_core_test.sd`.
- **G2:** texto/seleção/caret e foco por teclado sobre o modelo.
- **G3:** backends finos por alvo atrás do contrato, um de cada vez.
- **G4:** IME e acessibilidade como mapeamento do contrato, com probes
  externos como regressão — não como frente de produto.
