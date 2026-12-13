# Teste por scripts do RPCS3 Xbox

Execute na raiz do repositório, com Windows x64 e Python 3.11 ou mais recente:

```powershell
.\scripts\Testar-Rpcs3Xbox.ps1 -PackagePath .\build-native-d3d12\RPCS3Xbox-D3D12-LLVM-x64-0.1.35.21-RendererChoice.msix
```

O certificado público `.cer` ao lado do MSIX identifica o assinante esperado.
Use `-CertificatePath` para indicar outro certificado público. Não forneça o
PFX: este teste não precisa da chave privada. A assinatura é verificada sem
instalar ou confiar no certificado no Windows.

## O que é verificado

- Conteúdo x64 do MSIX, hashes dos blocos, dependências redistribuíveis
  incorporadas e registros de ativação local do WinUI.
- Assinatura CMS e correspondência com o certificado público informado.
  Os hashes assinados do mapa de blocos, tipos de conteúdo e catálogo também
  são conferidos, ligando a validação dos arquivos ao conteúdo assinado.
- Imports PE e presença do runtime C++.
- Inicialização do executável completo, repetida duas vezes: o depurador
  interrompe em `wWinMain`, antes de ativar a interface ou ler controles.
  O EXE do pacote deve corresponder exatamente ao build e ao mapa do linker;
  os dois renderizadores devem estar presentes no mapa.
- Renderização D3D12 fora da tela, com leitura de seis frames em três tamanhos,
  conversão BGRA, padding e sincronização de fila, por repetição.
- Chamadas x64 do resolvedor de imports: argumentos inteiros, ponto flutuante,
  pilha e reutilização após a primeira resolução.

Por padrão os componentes são recompilados a partir dos fontes. São necessários
Visual Studio C++ x64, Windows SDK, CMake e Ninja. O teste de inicialização
precisa de CDB já disponível no SDK ou no WinDbg; `-CdbPath` permite indicar
o executável. O script não baixa nem instala ferramentas.

`-BuildDirectory` indica o build completo com `bin/rpcs3_uwp.exe` e
`bin/rpcs3_uwp.map` (MSVC `/MAP`). O padrão é `build-native-d3d12/core`.
`-ComponentBuildDirectory` indica o build dos componentes (padrão:
`build-native-d3d12/check`). `-SkipBuild` usa os componentes existentes e
não garante que correspondam aos fontes atuais; seus hashes ficam no relatório.

## Isolamento e resultados

Nenhum pacote ou certificado é instalado, e o aplicativo instalado não é
aberto, alterado ou anexado ao depurador. Cada processo de teste recebe uma
área de trabalho privada, que nunca é exibida, e um Job Object exclusivo.
Teclado e mouse físicos continuam na área de trabalho do usuário. Não há
SendInput, SendKeys, hooks, bloqueio de entrada ou automação de interface.
O processo do app é interrompido antes da interface; os testes de componentes
não criam janelas nem consultam controles.

Um timeout encerra somente a árvore de processos criada para aquele teste.
Os limites são `-TimeoutSeconds` (120 por processo) e
`-BuildTimeoutSeconds` (900 para a compilação). `-Repetitions` ajusta as
repetições. Interações do usuário não são entradas do teste; uso concorrente
de CPU/GPU/disco ainda pode afetar os tempos. Não use os tempos como benchmark.

Os logs, o layout extraído e `summary.json` ficam em uma nova subpasta de
`build-native-d3d12/diagnostics`. Use `-OutputDirectory` para mudar esse local.
Os resultados anteriores são preservados. O código de saída é 0 para PASS e
1 para FAIL. Pré-requisitos ausentes são falhas, não sucessos silenciosos.

Modos disponíveis: `-Mode All` (padrão), `Package`, `Startup` e `Components`.
`Startup` também valida o pacote antes de executar sua cópia extraída.

## Limites

Este é um diagnóstico de pacote, inicialização e componentes em um PC Windows.
Não comprova ativação XAML dentro do sandbox UWP, confiança da cadeia do
certificado, criação de dispositivo Dozen dentro do UWP, alternância de
renderizador pela interface, execução de jogos PS3 ou funcionamento no Xbox.
Esses itens aparecem como não validados no relatório; o teste não tenta
instalar o MSIX para verificá-los.

## Verificar o próprio diagnóstico

```powershell
python -m unittest discover -s scripts/diagnostics -p test_diagnostics.py -v
```

Esses testes cobrem rejeição de payload adulterado e caminhos que escapariam
do layout, confirmação da área de trabalho privada e encerramento de uma
árvore que excedeu o tempo enquanto outro teste independente continua.
Não instalam pacotes, não usam o aplicativo instalado e não enviam entrada.

## Firmware e jogo PS3 fora da tela

```powershell
.\scripts\Testar-Rpcs3Xbox-Gameplay.ps1 `
  -FirmwarePath 'C:\caminho\PS3UPDAT.PUP' `
  -GamePackagePath 'C:\caminho\Limbo.pkg' `
  -RuntimePackagePath '.\build-native-d3d12\RPCS3Xbox-D3D12-LLVM-x64-0.1.35.21-RendererChoice.msix'
```

Esse comando compila o alvo opcional `rpcs3_uwp_gameplay` e executa o núcleo
real com D3D12 nativo e as opções LLVM do build. As DLLs são apenas extraídas
do MSIX; o pacote Windows não é instalado. O firmware e o PKG PS3 são
extraídos para `user/rpcs3` dentro de uma nova pasta de teste. Os originais
e os dados do aplicativo instalado não são alterados.
Esse modo requer Pillow já disponível no Python para verificar os pixels
das capturas; o script não instala essa dependência.

O executável de diagnóstico tem uma definição de compilação exclusiva:
não inicializa XAML, telemetria, teclado, mouse ou controles físicos.
O primeiro controle é virtual e recebe somente `autopress`, escrito pelo
script. `-InputScript` permite fornecer outro roteiro de botões, no formato
documentado em `uwp_input.h`. A área de trabalho privada e o Job Object
continuam sendo usados. Os binários normais do aplicativo não recebem esse
modo e o executável de diagnóstico não entra no MSIX.

`-Seconds` controla o tempo após a primeira observação de Emu.IsRunning
(padrão: 180); a inicialização tem um limite adicional de 600 segundos.
`-ReuseRun` pode apontar para uma execução anterior: cópias dos arquivos do
firmware, jogo, caches e saves de teste são reutilizadas em uma pasta nova,
após conferir os hashes dos arquivos de entrada. `-SkipBuild` pula o build.

Os resultados ficam em `build-native-d3d12/gameplay/<execução>/`:
`summary.json`, `process.log`, `user/samples.csv`, `user/frames/*.png` e
`user/rpcs3/RPCS3.log`. O CSV registra contagem de frames publicados,
intervalos, resolução, tempo de CPU e memória. Capturas PNG são feitas a
cada cinco segundos e podem acrescentar custo ao teste. Não há apresentação
D3D11/XAML nesse executável: os resultados são de um PC fora da tela.

`CAPTURED_UNCLASSIFIED` significa que houve frames e saída limpa, sem afirmar
que houve imagem correta ou gameplay. É obrigatório inspecionar as capturas
antes de classificar abertura, menu e gameplay. Frames pretos e tempos de
compilação não são FPS de gameplay. Execuções com o depurador são apenas
diagnósticas e não devem ser usadas para comparar desempenho.
Quando todas as capturas são pretas, o resultado é `FAILED_BLACK_FRAMES`
e o código de saída é 1, mesmo que o processo tenha terminado sem exceção.

Controle virtual durante a execu��o (sem injetar entrada no Windows):

```powershell
python scripts/diagnostics/set_virtual_pad.py --run <pasta-da-execucao> --buttons right --hold-ms 10000
```

O arquivo `user/controller.buttons` � lido apenas pelo bin�rio de diagn�stico.
Dire��es acionam o direcional digital e o anal�gico esquerdo nesse bin�rio.
O comando solta os bot�es ao terminar e registra a a��o em `virtual-input.jsonl`.

Compara��o de desempenho em uma janela de gameplay previamente conferida
nas capturas (tempo contado ap�s `Emu.IsRunning`):

```powershell
python scripts/diagnostics/summarize_performance.py --run <execucao-base> --run <execucao-nova> --start 65 --end 115 --output comparacao.json
```

A m�dia usa frames divididos pelo tempo amostrado; os m�nimos e m�ximos
s�o de amostras de aproximadamente um segundo, n�o tempos individuais de
frame. O resumo n�o classifica automaticamente a fase. Para comparar, use
os mesmos firmware, PKG, roteiro, resolu��o e cache inicial, e evite builds
ou outros testes concorrentes durante a janela medida.

Para estabilidade, o bin�rio de diagn�stico registra cada publica��o em
`user/frame-times.csv`; `user/running-start-ms` permite selecionar a mesma
janela do CSV de amostras. `summarize_performance.py` calcula p50/p95/p99,
1% low (m�dia do pior 1% dos intervalos), pausas acima de 33,33/50 ms e
tempo dentro do or�amento de 60 FPS. `stable_near_60` requer m�dia >=58 FPS,
p95 <=18,5 ms, p99 <=25 ms e 1% low >=50 FPS. Ainda � necess�ria a revis�o
visual da gameplay; t�tulos, menus e transi��es n�o passam a ser gameplay
por alcan�arem um contador de frames alto.

`limbo-stability-pad.txt` caminha para os dois lados na floresta inicial
para evitar que uma morte ou transi��o do trial domine a compara��o.
A op��o Python `--rsx-idle-sleep 0` � um experimento expl�cito com giro
cont�nuo; ela n�o muda o padr�o do aplicativo. Execu��es sob CDB n�o s�o
comparadas por FPS. O mapa do linker � copiado junto ao bin�rio quando
dispon�vel, preservando a resolu��o de endere�os de uma falha.

`--warm-cache-run <execucao>` reutiliza somente `user/rpcs3/cache` dessa
execu��o, validando hashes do PUP e PKG. Pode ser combinado com
`--reuse-run <instalacao-base>` para manter os mesmos saves e estado inicial
sem recompilar todo o caminho de gameplay a cada repeti��o. A condi��o de
cache aquecido deve ser informada no relat�rio. `--performance-qos` aplica
a pol�tica apenas ao processo criado pelo runner, como experimento A/B;
na vers�o final o pr�prio D3D12 ativa e restaura sua pol�tica durante a
emula��o, portanto esse argumento n�o � necess�rio para o benchmark.

Para jogos PSN que exigem uma licenca RAP fornecida pelo usuario, passe
`-LicensePath <arquivo.rap>` ao wrapper PowerShell ou `--license <arquivo.rap>`
ao runner Python. O arquivo deve ter 16 bytes e e copiado somente para
`user/rpcs3/dev_hdd0/home/00000001/exdata` na execucao isolada. Os bytes da
licenca nao sao escritos no relatorio. A ausencia da licenca e falha de
inicializacao; nao representa desempenho do renderer.

O resumo inclui `stable_near_30`: media >=29 FPS, p95 <=36 ms, p99 <=40 ms
e 1% low >=25 FPS. A classificacao ainda exige revisao visual da gameplay;
menus, videos e compilacao inicial ficam fora da janela medida.

`-StartupSeconds` / `--startup-seconds` define o limite separado de preparacao
LLVM (600 segundos por padrao, ate 7200). Isso nao prolonga a janela medida
apos `Emu.IsRunning`. Para jogos grandes, use por exemplo 1800 e reaproveite
o cache somente depois de a execucao anterior terminar.


Ground Zeroes renderer comparisons (native Windows component, no installation):
use gameplay.py with a user-supplied firmware/PKG/RAP and the same warm Continue
profile. ground-zeroes-perf-pad.txt uses only the private virtual controller.
Review captures before choosing a gameplay interval; the mission-start prompt
is not gameplay. Run performance_report.py --run RUN --phase gameplay --start S
--end E. It includes the existing summarize_performance.py per-frame p95/p99
and 1-percent-low criteria, and labels one-second sample percentiles separately.

--vertex-upload auto chooses the fenced direct-upload raw vertex path on UMA
and the device-local copy path on discrete GPUs. direct/copy are diagnostic A/B
overrides. Capture images and renderer errors must be checked with either path.
A warm-cache run avoids an unnecessary first copy of the old cache subtree;
asset hashes are memoized only within a process using path/size/mtime identity.


For low-FPS navigation, set_virtual_pad.py --run RUN --buttons cross
--hold-ms 500 --hold-frames 3 --timeout-ms 30000 keeps the private virtual
button held until both the minimum duration and presented-frame delta are met.
The timeout always releases buttons and axes. virtual-input.jsonl records
observed frames and timeout status. Frame delivery alone does not prove that
the game accepted the action. Inspect the next capture before another command.
Do not overlap these commands with a timed input script.

--patch-file and --patch-config import explicitly selected RPCS3 patches only
into the isolated profile; hashes are recorded in summary.json. The NPUA70265
MLAA patch is a title compatibility workaround. Cinematic playback with it is
neither gameplay confirmation nor a generic MLAA emulation fix.
