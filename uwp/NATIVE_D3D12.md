# Experimental native D3D12 backend

The backend in `rpcs3/Emu/RSX/D3D12` was imported from the supplied
`rpcs3-d3d12-main/D3D12` directory. The current port uses `rsx::render_backend`,
not the donor's retired `GSRender`/RSX-thread inheritance. The existing RSX core,
Vulkan backend and UWP frontend are retained.

## Integration

- `RPCS3_UWP_D3D12=ON` adds the backend to `rpcs3_emu`, links the Windows SDK
  D3D12/FXC libraries and defines `HAVE_D3D12` for the frontend and factory.
- The option requires `RPCS3_UWP=ON`, Windows and MSVC or clang-cl. It is OFF
  by default. The existing Linux/Zig toolchain cannot compile this WRL/C++/WinRT
  backend; the configuration explicitly rejects that combination.
- Native source files compile with `WINAPI_FAMILY_APP`. UWP builds use direct
  SDK imports instead of the donor's desktop `LoadLibrary` branch.
- A native build creates its own feature-level-11_0 device and DIRECT queue.
  It renders offscreen, waits for completion and reads SDR RGBA8 into tightly
  packed BGRA8 rows for `GSFrameBase::present_frame`. The existing XAML/D3D11
  composition shell owns the window, swapchain and final Present.
- Framebuffer binding, texture/program resolution and draw completion use the
  current context/core hooks. Context switches commit watched guest surfaces.
  Surface faults, read/write barriers, semaphore completion and pause/control
  requests are connected to the backend's synchronization queue.
- Native builds select D3D12 at startup. `LocalState/null_renderer` selects Null;
  when Vulkan was also compiled, `LocalState/vulkan_renderer` selects Dozen.

## Build verification on Windows

From a Visual Studio developer shell, with CMake and Ninja available:

```powershell
cmake -S uwp/d3d12-check -B build-d3d12-check -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-d3d12-check --parallel 4
ctest --test-dir build-d3d12-check --output-on-failure
```

The check builds all 19 native source files and the real renderer factory into
`rpcs3_d3d12_check.lib` against the actual core headers and APP-partition SDK.
Its GPU test links and executes the production device/readback implementation.
A second test verifies the MSVC lazy thunk ABI on the initial and cached paths.
It checks six readbacks at 1x1, 17x3 and 257x5: queue ordering, repeated resource
use, SDK row padding and RGBA-to-BGRA channel order.

The integrated core can also be configured with:

```powershell
cmake -S . -B build-native-core -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DRPCS3_UWP=ON -DRPCS3_UWP_D3D12=ON -DUSE_VULKAN=OFF `
  -DWITH_LLVM=OFF -DUSE_FAUDIO=OFF -DUSE_SDL=OFF -DUSE_LTO=OFF `
  -DUSE_SYSTEM_CURL=OFF -DUSE_SYSTEM_ZLIB=OFF `
  -DUSE_SYSTEM_LIBPNG=OFF -DUSE_SYSTEM_OPENAL=OFF
cmake --build build-native-core --target rpcs3_emu --parallel 4
```

`WITH_LLVM=OFF` makes this a core compilation check using the interpreter paths;
it does not verify the PPU/SPU LLVM recompilers. A gameplay build needs compatible
LLVM and UWP FFmpeg libraries, and a working frontend/package toolchain.
The MSVC application build uses generated MASM lazy-import thunks (with x64
unwind metadata), SDK/OneCore import libraries and the Windows SDK packaging
tools. The original GNU assembly path remains available for Zig builds.

## Full MSVC application with LLVM

Build FFmpeg 8.1 in an MSYS shell inheriting the Visual Studio developer
shell environment, with `clang-cl.exe`, `lld-link.exe`, `llvm-nm.exe` and
`lib.exe` on PATH:

```sh
uwp/toolchain/build-ffmpeg-msvc.sh ffmpeg-src build-ffmpeg ffmpeg-install 4
```

In the developer shell, configure the full application using the bundled LLVM:

```powershell
cmake -S . -B build-uwp-msvc -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DRPCS3_UWP=ON -DRPCS3_UWP_D3D12=ON -DUSE_VULKAN=OFF `
  -DWITH_LLVM=ON -DBUILD_LLVM=ON -DLLVM_TARGETS_TO_BUILD=X86 `
  -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_ZSTD=OFF `
  -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_DIA_SDK=OFF `
  -DRPCS3_UWP_FFMPEG_LIB_DIR=C:/path/to/ffmpeg-install/lib `
  -DUSE_FAUDIO=OFF -DUSE_SDL=OFF -DUSE_LTO=OFF `
  -DUSE_SYSTEM_CURL=OFF -DUSE_SYSTEM_ZLIB=OFF `
  -DUSE_SYSTEM_LIBPNG=OFF -DUSE_SYSTEM_OPENAL=OFF
cmake --build build-uwp-msvc --target rpcs3_uwp rpcs3_uwp_importcheck --parallel 8
```

`llvm-objdump.exe` must be on PATH for the import-check generator.
The MSVC FFmpeg libraries use `.lib`; the Zig libraries continue using `.a`.
The build does not install the application or the certificate.

To package completed executables, use `uwp/package/package-msvc.ps1` with
`-BuildDirectory`, `-OutputPath`, `-CertificatePath`, `-UwpCrtPackage` (the SDK's signed x64 `Microsoft.VCLibs.x64.14.00.appx`)
`-WinUiNuget` (the official Microsoft.UI.Xaml 2.8.7 NuGet archive), and
`-Python`. Alternatively, `-CrtDirectory` can point to extracted UWP
`*_app.dll` files; the ordinary OneCore CRT DLLs do not replace the App CRT.
The script stages a new layout, sets the manifest Publisher from the PFX,
copies the UWP App CRT and SDK FXC DLL, audits PE imports, runs MakeAppx and
SignTool, and verifies the CMS signature without trusting/installing the cert.
It refuses to overwrite an existing output package. Password-protected keys
can be supplied using the optional SecureString `-CertificatePassword`.

## Validation boundaries

The GPU test is a standalone Windows process. It does not install a package,
launch the emulator, send telemetry, execute a PS3 game or validate Xbox hardware.
No performance or game-compatibility claim follows from compilation.

Presentation currently performs a synchronous GPU-to-CPU copy per frame and
allocates readback resources per call. A shared GPU presentation path is future
work. The shell consumes SDR BGRA8; HDR output is not supported by this bridge.
The experimental donor's RSX/shader, tiled-surface and partial-clear limitations
still require game testing. Its historical `PORTING.md` and
`PSO-DRED-INTEGRATION.md` describe a different host and are not current test
results for this repository.

## Local full-package verification (2026-12-06)

The Release x64 application and import-check executable linked successfully
with `RPCS3_UWP_D3D12=ON`, `WITH_LLVM=ON`, bundled LLVM 22.1.8 and static FFmpeg
8.1 UWP libraries (clang-cl, `HAVE_UWP=1`, `HAVE_WINRT=1`). Vulkan was disabled.
The final layout passed the static dependency check for 14 x64 PE files.
An additional comparison verified 409 imports against the exports of the
packaged DLLs, including the SDK's UWP CRT 14.0.33519.0.

MakeAppx produced `RPCS3Xbox-D3D12-LLVM-x64-0.1.35.19.msix`; SignTool signed it
using the supplied PFX (`CN=rodri`). CMS signature verification succeeded
without installing/trusting the certificate. The public certificate was
exported alongside the package. No package, certificate or application was
installed or launched during this verification. Xbox/game execution and WACK
were not tested. The existing Microsoft.UI.Xaml.2.8 framework dependency in
the manifest remained required in that initial package.

The subsequent `SelfContained.msix` layout embeds WinUI 2.8.7, its assets,
license, and 136 activatable classes alongside the App CRT and FXC DLLs.
`embed_winui.py` omits the framework detector registrations so WinUI uses
app-local URIs, and merges the original PRI into the RPCS3Xbox main map.
The merge checks all 190 resource names and 13,875 candidates, including
26 embedded resources, against the original. No PackageDependency remains;
Windows.Universal platform APIs still come from the operating system.
This is static packaging validation, without installing or running the app.
## Startup splash hang fix (2026-12-07)

The installed 0.1.35.19 process was sampled noninvasively with CDB. Its main
thread was sleeping inside `report_fatal_error`, called by the static
`s_exception_handler_set` initializer before CRT initialization completed.
The caller's failure branch and string identified
`SetUnhandledExceptionFilter() failed.` The API returns the previous filter;
a null previous filter is normal and must not be treated as registration
failure. `Utilities/Thread.cpp` now registers it without this invalid check.
The checked return from `AddVectoredExceptionHandler` remains unchanged.

Version 0.1.35.20 includes this fix. Linker maps are generated alongside the
MSVC executable to resolve startup failures even in Release builds. Startup
validation stops a separate unpackaged copy at `wWinMain`; it does not
establish packaged XAML, gameplay or Xbox behavior. No package or certificate
is installed by this validation.

The next startup check exposed an additional initialization-order bug:
`vm::g_base_addr` called `utils::VirtualAlloc2` before its imported-function
pointer was initialized. The UWP memory API aliases in `vm_native.cpp` now
use direct wrappers, avoiding cross-translation-unit initialization order.
The complete corrected executable reached the `wWinMain` breakpoint
(`STARTUP_REACHED_WWINMAIN_PASS`, `build-native-d3d12/startup-fixed2.log`).
The final artifact has the suffix `SelfContained-StartupFix.msix`.
## Renderer selection

Settings > Renderer selects Default (Vulkan / Dozen) or D3D12 native when
both backends are compiled. The Renderer entry is saved in config.yml and
is preserved on application startup. The selection takes effect at the next
game boot; the running backend is not replaced. Single-backend builds only
list the backend they provide. LocalState/null_renderer and vulkan_renderer
remain explicit diagnostic overrides.

For an MSVC dual-backend build configure `USE_VULKAN=ON` and
`RPCS3_UWP_D3D12=ON`, and set `RPCS3_UWP_VULKAN_INCLUDE_DIR` to Vulkan-Headers
include. The Vulkan shim generator supports MASM thunks on MSVC. Package the
UWP `vulkan_dzn.dll`, `dxcompiler.dll`, `dxil.dll` and their redistribution
licenses using `package-msvc.ps1 -VulkanRuntimeDirectory` alongside the native
backend dependencies. This directory must contain `Mesa-LICENSE.rst`,
`Mesa-MIT-LICENSE.txt` and `DXC-LICENSE.txt` as well as those three DLLs.

The local 0.1.35.21 MSVC Release build linked both D3D12GSRender and VKGSRender
with LLVM enabled. A separate unpackaged copy again reached wWinMain under
CDB (`startup-dual.log`). The Dozen DLL and global version entry point loaded
in an unpackaged smoke check; creating an instance in that context returned
VK_ERROR_INITIALIZATION_FAILED. Packaged Vulkan device creation, switching
through the UI, games and Xbox hardware have not been validated. The runtime
DLLs used for the package were copied from the local Shadps4-UWP UWP runtime
(Release) and are included directly, with their licenses and the App CRT.

## Reusable non-installing diagnostics

Run `scripts/Testar-Rpcs3Xbox.ps1 -PackagePath <signed.msix>` from PowerShell.
See [the diagnostic instructions](../scripts/diagnostics/README.md) for options,
prerequisites, isolation and validation boundaries. The script checks the
package and its signed metadata, compiles component checks, runs them without
input, and stops an isolated copy of the app at wWinMain. It installs nothing.

## Limbo offscreen diagnostic (2026-12-07)

The supplied PS3UPDAT.PUP validated as firmware 4.93. The supplied Limbo.pkg
identifies itself as LIMBO Trial, NPUB30373. Both were extracted only inside
fresh diagnostic user directories. Input file SHA-256 hashes were unchanged
after testing. No Windows package or certificate was installed.

Game execution exposed integration failures not covered by the standalone
clear/readback check. The fragment decompiler now declares the current core's
constant array/fetch macro; the draw clause leaves the cursor reset by next();
vertex layouts receive their owning context; relational HLSL helpers avoid
assignment parsing in the shared swizzle parser; shared vector/mix spellings
are mapped to HLSL. These fixes let the attempted run proceed without those
fatal errors, but do not establish correct rendering.

On Ryzen 5 5500 / Radeon RX 6600M, a subsequent non-debugger, cache-reused run
recorded approximately 180 seconds at 1280x720: 283 published frames and 35
captures. Every captured RGB pixel was black. Menu and gameplay were not
visually confirmed, so no valid per-phase FPS can be reported. The observed
publication rate (about 1.58 frames/s) is a black-output diagnostic counter,
not gameplay performance. Peak working set was 1,775,173,632 bytes.

Evidence: `build-native-d3d12/gameplay-limbo/performance-analysis.json`,
run `20261207-110929-20039ae3`. A final short check of the reusable script
returned `FAILED_BLACK_FRAMES` even though its process exited zero (run
`20261207-111422-aae4c8e2`). See `scripts/diagnostics/README.md` for the
firmware/game runner and its offscreen/UWP/Xbox validation boundaries.

## Correções de imagem e retenção de superfícies — 2026-12-07

A tabela de constantes do fragment program agora vem de
`FS.properties.constant_offsets`, conforme o decompilador atual. A antiga
busca de nomes `fc<offset>` produzia uma tabela vazia e constantes zeradas.
O remapeamento de texturas A8R8G8B8 vindas da memória considera o formato
BGRA produzido pelo uploader compartilhado. Superfícies compatíveis mantêm
seus dados na GPU entre trocas de framebuffer; aliases incompatíveis são
sincronizados e o conjunto observado tem limite de retenção. Reassociar uma
superfície não limpa seu estado dirty nem restaura RAM antiga sobre ela.
Nenhuma dessas decisões depende de título ou identificador de jogo.

O teste PS3 `gs_gcm_basic_triangle.elf` passou pelo backend completo e
produziu o triângulo colorido. Limbo NPUB30373 passou a mostrar título,
floresta e personagem na gameplay. Evidência inicial:
`build-native-d3d12/gameplay-limbo-fix/20261207-114402-cfa08f0e/user/frames/t_000070.png`.
A classificação visual e os resultados finais ficam no relatório de cada
execução; contagem de frames isoladamente não confirma gameplay. O teste
é no PC, fora da tela, sem instalar MSIX e sem validar hardware Xbox.

Validação final com o runtime do MSIX 0.1.35.22:
`build-native-d3d12/gameplay-limbo-fix/20261207-114746-27623c71/visual-review.json`.
As capturas `t_000113.png` e `t_000128.png` confirmam caminhada, avanço da
câmera e mudança do cenário. A janela amostrada de gameplay apresentou
aproximadamente 13,8 FPS no PC; não representa desempenho no Xbox. Houve
contenção com um diagnóstico de triângulo durante parte da execução.
O teste de regressão PS3 do triângulo foi repetido com o binário final:
`build-native-d3d12/d3d12-triangle-regression/20261207-114842-2e5bee6e/`.
O pacote assinado e autocontido passou conteúdo, assinatura, imports,
inicialização até wWinMain, isolamento e testes de componentes:
`build-native-d3d12/diagnostics/20261207-114758-b4d96dca/summary.json`.
Nenhum pacote ou certificado foi instalado. Uma tentativa intermediária
com cache copiado de uma execução concluída terminou em access violation
na inicialização; o relatório visual preserva essa limitação e identifica
a execução. Os testes posteriores usaram o cache da instalação inicial.

## Desempenho genérico — 2026-12-07

A invalidação do cache agora atinge todos os aliases das páginas escritas,
sem descartar texturas em páginas independentes. O árbitro de proteção
evita operações idênticas e agrupa faixas contíguas de mesma proteção em
chamadas ao sistema; permissões mistas do guest usam o caminho preciso por
página. Sobrepor uma textura a uma superfície dirty continua mantendo a
proteção mais restritiva. O teste `d3d12_guest_pages_test` cobre 1.024
páginas, idempotência, sobreposição, remoção, mudança de endereço e clear.

A apresentação CPU reutiliza staging, allocator, command list, fence e
evento por thread/dispositivo/fila. A reutilização acontece somente após
o fence da leitura anterior; a capacidade cresce quando necessário. Não
há redução de resolução, descarte de draws ou regra por identificador de
jogo. O teste de apresentação cobre leitura repetida, BGRA e row padding;
foi ampliado para mudanças de tamanho e fila.

`D3D12 CPU profile us` separa os custos já medidos por draw, e
`D3D12 readback CPU us` mede o caminho final até a publicação CPU. O adapter
é registrado para identificar explicitamente hardware ou software.
Os relatórios das repetições usam `scripts/diagnostics/summarize_performance.py`
e ficam em `build-native-d3d12/limbo-performance/`. Os números são de PC
fora da tela, com firmware 4.93 e Limbo Trial NPUB30373, não de Xbox.

Comparação final, janela de gameplay de 65 a 115 segundos após
`Emu.IsRunning`, mesma resolução 1280×720, firmware, PKG e cache inicial:
base sem builds concorrentes: 13,666 FPS; otimizado: 28,136 FPS; repetição
do mesmo binário otimizado: 44,973 FPS, com trechos perto de 60 FPS. As
cenas alcançadas variam com o progresso e os tempos; não foi estabelecido
um mínimo constante de 30 FPS em toda a gameplay. As três execuções
terminaram com código zero e sem erros registrados pelo renderizador.
A revisão visual, hashes e métricas ficam em
`build-native-d3d12/limbo-performance/reviewed-performance.json`.
O MSIX assinado 0.1.35.23-Performance passou conteúdo, assinatura, imports,
inicialização e testes isolados; não foi instalado.

## Estabilidade e tentativa de 60 FPS — 2026-12-07

As esperas por semáforos deixam de submeter command lists vazias. O estado
de trabalho pendente é marcado em draws, clears e restaurações de targets,
e consumido por submissão/reset; segmentos temporais pendentes continuam
sendo submetidos. Buffers UPLOAD mantêm o mapeamento até o fim de sua
geração; a retenção por fence permanece obrigatória no crescimento.
`d3d12_streaming_upload_test` verifica cópias GPU das gerações antiga e
nova e a reutilização do mapeamento.

A apresentação CPU passa a usar duas posições de readback: publica a
cópia anterior e grava a seguinte sem esperar pela conclusão desta última.
A fila mantém a ordem, não descarta frames e tem um frame adicional de
latência. Fonte, staging, allocator e fence permanecem vivos até a cópia
terminar. Mudanças de dispositivo/fila retiram primeiro o produtor anterior;
o desligamento drena a última cópia. O teste de apresentação verifica 20
frames síncronos e 20 em pipeline, dados BGRA, padding, tamanhos crescentes
e decrescentes, troca de fila e ausência de duplicação no drain.

O backoff do FIFO/sema UWP tenta um timer de alta resolução por thread,
com fallback para a espera existente. Não altera a resolução global de
timers. API e flag estão documentadas pela Microsoft:
https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-createwaitabletimerexw
O teste de timer mede a espera sem impor um teto sensível à carga do PC.

Uma falha intermediária foi localizada em `resolve_sampler_state`: objetos
antigos tinham zero dependências no Ninja e usavam layout antigo do
backend. Todas as unidades nativas e a factory foram reconstruídas, com
dependência explícita da correção de prefixo de includes do MSVC. Após a
migração, PipelineState registrou 155 headers e a factory 254. As execuções
anteriores a essa reconstrução são excluídas da validação de estabilidade.
Os artefatos de falha foram preservados em `build-native-d3d12/limbo-60fps`.

### Caminho final de publicação assíncrona (0.1.35.26)

O modo final substitui a coleta da cópia anterior na thread RSX por um
worker com três posições próprias. Só a thread produtora grava e submete
comandos D3D12; o worker espera os fences, mapeia staging, converte BGRA e
publica os pixels. Uma posição só fica livre após GPU e consumidor
terminarem. A fila é FIFO e aplica backpressure quando cheia, preservando
a contagem e a ordem. Na parada, todas as cópias são retiradas antes de
liberar fonte, staging, allocator, fila e callback. Falhas do consumidor
voltam ao produtor; testes cobrem falha e criação de um novo worker.

O callback UWP troca a propriedade dos vetores sob `g_frame_mutex`. O
worker pode reutilizar o vetor devolvido, enquanto um consumidor que move
e retém o vetor mantém propriedade exclusiva. O teste verifica também
que um buffer retido não é sobrescrito. A UI já guarda seu próprio vetor
antes de liberar o mutex. O caminho não depende do identificador do jogo
e não reduz resolução nem remove draws. Os testes de apresentação cobrem
20 frames síncronos, 20 em pipeline, 40 assíncronos, fila/ordem/tamanhos,
consumidor lento, erro e recuperação.

A política de desempenho do processo é ativada pelo D3D12 durante a
emulação e restaura o estado salvo ao parar. Ela solicita HighQoS e que
os pedidos de resolução de timer do próprio processo sejam respeitados.
Não muda a prioridade nem a política global de energia; APIs/flags não
suportadas usam o fallback. O limitador UWP usa espera de alta resolução
com cauda curta de precisão, mantendo Clock scale e VBlank originais.
Referência da API de QoS:
https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-setprocessinformation

Os ganhos do backend são separados dos ajustes do harness: o controle
virtual passou a consultar o arquivo ao menos a cada 16 ms e a incrementar
o packet number somente quando muda de estado, conforme XInput. Capturas
reutilizam capacidade de memória e a gravação dos intervalos usa buffer.
Isso remove sobrecarga artificial do teste e não faz parte do binário
normal de controle físico. `--warm-cache-run` copia somente os caches de
compilação de uma execução compatível; jogo, firmware e saves continuam
vindo da referência inicial. A origem é registrada no JSON.

### Resultado final reproduzido: 60 FPS de media, estabilidade ainda parcial

Duas execucoes finais com o mesmo binario 0.1.35.26, cache de compilacao
preaquecido e resolucao 1280x720 atingiram 59,833 e 59,404 FPS de media
no intervalo de gameplay de 65 a 140 segundos. Capturas desse intervalo
foram revisadas e mostram o personagem na floresta. O p99 foi 18,921 e
21,385 ms; o 1% low foi 46,540 e 33,514 FPS. Nenhuma execucao apresentou
intervalos acima de 50 ms. O criterio estrito de estabilidade nao passou.
Nao se deve apresentar estes resultados como 60 FPS totalmente estaveis.

Relatorio: `build-native-d3d12/limbo-60fps-final26/reviewed-performance.json`.
Validacao do pacote assinado e dos componentes:
`build-native-d3d12/diagnostics/20261207-212738-cc475e34/summary.json`.
O teste executa o core completo no Windows em desktop privado, com entrada
virtual temporizada. Nao instala MSIX ou certificado e nao valida gameplay
na ativacao UWP/XAML nem no hardware Xbox. As otimizacoes sao genericas;
nao foram adicionadas regras por identificador do Limbo.


### Shared RSX compilation screens and metrics (0.1.35.38)

Native D3D12 enables the same `display_manager`, shader-loading message dialog,
compile notification and performance metrics overlay used by Vulkan. Shader
cache read-ahead uses the shared loading/progress message source; the UWP PPU
loading model no longer substitutes renderer-specific shader/pipeline screens.
D3D12 read-ahead loads DXBC files, not reconstructed guest PSOs; its compilation
bar does not invent completed pipeline work.

Compiled overlay geometry, fonts and images are copied on the RSX thread, then
composited onto owned CPU presentation frames. UI-only and paused refreshes use
the last clean frame without closing or submitting guest command lists. Async
readback slots own each submission's callback and UI snapshot. Performance
settings apply immediately through the existing frontend callbacks.

Script regression: run `scripts/diagnostics/gameplay.py --native-overlays` with
`--input-script scripts/diagnostics/overlay-pad.txt` and
`--menu-script scripts/diagnostics/overlay_actions.txt` (110 seconds or longer).
After completion, run `scripts/diagnostics/overlay_report.py --run <run-dir>`.
It checks loading bars at 0/50/100, overlay visibility, live metrics, relocation,
graphs, pause/resume and frame delivery using PNG captures and menu events.
The test uses a private desktop and virtual pad; it installs no package.
Windows validation does not establish Xbox hardware validation.


### Command-list retirement and diagnostic freshness (0.1.35.39)

Intermediate asynchronous submissions retain their command-list identity until
GPU completion. Recording continues in a distinct list using the same allocator;
completed synchronous readbacks can reset their list. The storage fence retires
old lists before allocator reset, and capacity reclamation bounds the retained
list count. Guest-label, semaphore, capacity and presentation closes record a
specific context, submission generation and descriptor/list counts on failure.
This addresses a lifetime hazard; the supplied Xbox Close failure was not
reproduced by the Windows debug-layer baseline, so Xbox confirmation is required.

Diagnostic reports include session IDs, sequence numbers and write time. A new
session publishes immediately and resets counters. Reports are flushed before
atomic replacement and read back for verification. Sharing/replacement failures
are logged and retried; the next periodic failed-session snapshot refreshes both
latest and last-failure. Session-specific snapshots identify the current launch
when an exporter retains an old alias. No partially written JSON replaces a
published report.

`native_pso_library.py` now checks 32 separately owned queued command lists,
fenced retirement, JSON refresh while an exporter denies replacement, recovery
after that handle closes, and session rollover. These are Windows component
regressions, separate from gameplay and Xbox hardware validation.


### Recording validation and draw-state restoration (0.1.35.40)

Guest draw preparation initializes and copies all 16 fragment and four vertex
texture/sampler entries, using dimension-appropriate null bindings for unused
slots. All eight root parameters are set for each draw. This also satisfies the
stricter descriptor initialization rules documented for resource-binding tiers:
https://learn.microsoft.com/en-us/windows/win32/direct3d12/hardware-support

CPU constant reads/uploads precede root-state binding. Indexed draws restore the
index view after texture uploads, alias readbacks and temporal list boundaries;
the early IASetIndexBuffer cannot be relied on across a command-list reset.
Procedural draws receive a minimum four-byte raw stream instead of a zero-element
SRV. These are shared renderer changes without game-title conditions.

The per-list command_trace ring retains at most 128 diagnostic records for
texture descriptors, copies, root bindings, render targets, scissor, index view,
pipeline/draw parameters and Close. It is a trace of the principal guest draw
path, not a complete GPU API capture. Close publishes it in graphics.command_trace;
preflight detects incomplete emulator bindings, alignment and heap bounds before
issuing a draw and preserves the trace on validation failure.

The SDK negative control produces message 211 for an absent index buffer. On
Windows this is a warning with defined zero reads and Close can succeed; it does
not reproduce or establish the cause of the Xbox E_INVALIDARG. The original Xbox
failure still requires hardware confirmation. The corrections remove identified
state-loss/initialization hazards and provide evidence if another rejection occurs.

Scripted gameplay accepts --recording-reset to force one synchronous list reset
between index upload and final draw binding. It submits and fences that prefix,
then verifies continued rendering through the normal renderer. Run close_report.py,
recording_report.py and overlay_report.py after the isolated gameplay run. The
component suite separately checks the SDK warning, a restored indexed GPU draw,
and negative preflight cases. No package installation or physical input is used.

The gameplay action scheduler guards against unsigned time underflow when the
sampler publishes its start time between main-thread clock reads. Menu timeline
CSV records actual action times; overlay checks use those intervals and reject
actions dispatched before their scheduled time.


### 0.1.35.41: portable texture formats and recording-local barriers

DXGI format 69 (G8R8_G8B8_UNORM) is a packed RGB pair, not a two-channel
texture. Guest G8B8/HILO8 now use RG8 with the matching component mapping.
The shared CPU uploader already expands the two packed guest RGB-pair formats
and UWP RGB5A1 to BGRA8; their resource/SRV format and upload allocation now
match that output. This has no title-specific condition. Final presentation RGB
and opacity handling remain unchanged.

Uploads use GetCopyableFootprints for the actual host resource, including mip,
array and 3D subresources. Allocation covers complete padded rows written by the
CPU converter, not merely the last useful byte returned by the API.
https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12device-getcopyablefootprints

All native barrier sites pass through a per-command-list state tracker. Only
states established by earlier transitions in that recording are authoritative:
stale StateBefore is corrected, redundant transitions are omitted, and a repeated
UAV state emits a UAV barrier. Mixed mip/layer/depth-stencil plane states are
split as necessary. First-use states remain the caller's responsibility; the
tracker does not guess global states across lists or implicit promotion/decay.
Split/alias barriers and opaque external FidelityFX dispatch invalidate affected
knowledge. Resource identities are retained until the caller's fenced reset.
https://learn.microsoft.com/en-us/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12

Close publishes graphics.resource_trace (last 128 transition observations),
including format, requested/effective before, after, subresource and correction
counters. An unsupported private-data interface falls back to ordinary barriers
and reports supported=false. This is supplementary evidence, not a full GPU
capture or proof that every command in a list is valid.

native_pso_library.py runs 18 shared-converter/GPU-load/pixel-readback cases for
six guest formats and odd/even dimensions. It also executes mixed depth/stencil
plane transitions and rejects SDK error/corruption messages. The footprint
planner is checked for cube mip chains and shrinking 3D depth. After gameplay,
portable_texture_report.py checks recorded RG8 use, absence of packed DXGI
formats 68/69 and successful presentation/Close. Windows regression success must
not be presented as reproduction or confirmation of the original Xbox HRESULT.


### 0.1.35.42: depth memory textures and resource-state preflight

Memory Z16 UNORM uses R16_UNORM rather than an integer SRV. Z24 UNORM is
converted to normalized R32_FLOAT after guest endian/swizzle decoding, excluding
stencil. RSX Z16F e4m12 and Z24F are decoded to R32_FLOAT with the common RSX
depth codec; neither is an IEEE half/float bit reinterpretation. Attachment SRVs
retain the existing native typeless depth/plane mapping. D1R5G5B5 forces alpha=1,
independent of its unused high bit. Presentation RGB is unchanged.

The component suite queries shader-sampling support for all 27 memory texture
mappings and executes 42 pixel-readback cases across 14 guest formats, including
four depth encodings, 16-bit packed colors and odd row widths. New-resource
creation checks the device's actual format/dimension/sampling support and reports
guest format, host format and required/available flags if unsupported. A passed
Windows capability query does not establish Xbox driver support.

Barrier preflight rejects incompatible exclusive write/read combinations,
missing RT/DS/UAV creation flags, DENY_SHADER_RESOURCE conflicts, invalid
subresources, invalid split flags, null transition resources and unknown barrier
types. Upload/readback heaps preserve immutable states; a read subset requested
for an upload heap stays GENERIC_READ without emitting an illegal transition.
Alias barriers with either resource null invalidate all recording-local state
knowledge. Split barriers are bounds/flag/state checked and forwarded; their
states are deliberately forgotten rather than guessed across split work.

Rejected transitions publish rejected/validation_error in resource_trace before
throwing. Twelve deliberate negative cases verify rejection before GPU recording;
a valid list then closes and executes without SDK errors. No game-title special
case or package/certificate installation is involved.


### 0.1.35.43: renderer performance experiments

Close retains full preflight/history collection but serializes diagnostic JSON at
presentation, every 500 ms for other submissions, and always on a failed Close.
Trace capture_context/capture_generation/capture_ms identify the sampled list;
close_count/snapshot_count/snapshot_us expose serialization work. A sampled
successful trace can predate the latest Close; failure captures are immediate.

Dynamic raw vertex streams can be read directly from the existing fenced upload
arena, using SRV FirstElement for each allocation. UMA devices select this path;
discrete devices retain DEFAULT-buffer copies. gameplay.py --vertex-upload can
force direct/copy for A/B diagnostics. GPU tests read two distinct nonzero upload
positions and compare exact red/green pixels. Upload generations still obey the
same completion fences; no in-flight address or descriptor is overwritten.

Immutable allocation footprints are cached on resource identity. Sampler decoding
uses register dirty bits independently of texture-content invalidation, and GPU
sampler banks are reused only for an unchanged global sampler epoch on the same
heap. Heap rotation or a fenced storage reset invalidates the bank. CPU SRV
contents and eight root bindings are still initialized for every draw.

Feedback copies can be reused while their bound source remains unchanged.
Color/depth/stencil write possibility invalidates the affected source before a
draw. Clears, target changes, CPU writes/restores and presentation clear the
cache. Source and snapshot COM identities remain owned; active submissions retain
their usual fenced references. GPU tests check unchanged red/green contents and
fresh blue contents after invalidation, including conservative depth-write logic.

The performance script reports average FPS and percentiles of sampled intervals;
these percentiles are not per-frame 1-percent lows. Captures must establish the
phase. Loading screens, menus, SPU compilation and first-boot work must not be
reported as gameplay FPS. Windows measurements do not establish Xbox performance.
No resolution reduction, shader effect removal or game-specific path is used.


Feedback snapshot allocation reuse is bounded to eight source identities and
128 MiB of driver-reported allocation bytes. Invalidation marks contents stale
without discarding a reusable allocation. Before copying changed contents again,
the snapshot transitions GENERIC_READ -> COPY_DEST -> GENERIC_READ on the same
queue, ordering all previous shader reads before overwrite. Target changes,
restores and clears invalidate contents conservatively; CPU writes and
presentation discard the pool. The GPU regression reuses the same allocation
for red/green then blue contents and compares all pixels after each copy.


### Coherence and volume-texture performance (0.1.35.44)

Linear, single-mip ARGB8 3D textures can consume an exact-base 2D color surface
without a CPU readback when its width/pitch and flattened slice rows match.
`D3D12VolumeAlias.h` copies raw bytes through two buffer footprints, preserving
BGRA/RGBA word bits and slice order. Bordered, swizzled, padded guest pitches, depth,
multisample, mipmapped and incompatible layouts retain the materialization path.
Fresh volume images and depth/half format aliases use bounded caches (32 MiB
per cache, eight source identities). Source writes, restores, clears and CPU
invalidations invalidate their contents; changing attachment bindings alone
does not. Recorded command storage retains scratch resources until completion.

Surface watches mark only potentially written attachments dirty. Clear operations
force dirty tracking independently of draw masks. Already registered resources
avoid repeated guest-page validation. Protection arbitration now sweeps aligned
watch boundaries, preserving the strongest overlap and writable gaps without a
page-by-watch traversal. A 4,000-operation differential test checks this policy.
Sampler comparison mode is recomputed per shader use, including clearing the
comparison bit when a regular shader follows a shadow shader.

`gameplay.py --profile-renderer` enables optional inclusive CPU stage timings and
surface-download/alias metadata in the isolated test root. Normal app execution
does not enable this profiler. `renderer_profile.py --run RUN --start S --end E`
summarizes a running-time interval; nested stage durations must not be summed.
`performance_report.py` requires `--visual-confirmed` before accepting a gameplay
result or stable-FPS goal. Inspect the captures first: a mission-start prompt can
otherwise look like an ordinary running frame to telemetry.

The GPU depth-alias test now checks exact cached pixels, invalidation, a linear
2D-to-3D copy with three padded slices in both RGBA/BGRA formats, and SDK validation
errors. Readback includes all depth slices for 3D diagnostic resources.

Frame-time CSV recording uses one writer and one monotonic timestamp under the
host frame mutex. Shader-loading and RSX frame producers must not reopen the
same path independently. Summaries retain the malformed-row count and reject a
stable-FPS claim if the timing file is corrupt, even when sampled FPS is high.

Depth/half format aliases retain their immutable descriptor heaps, converted
images and depth-plane scratch buffers across frames. A stale alias is recomputed
on the same queue after explicit GENERIC_READ-to-UAV and plane-read-to-copy
transitions; its descriptors are not rewritten while earlier GPU work can use
them. Recycling requires the same source, root signature, pipeline and output
format. The cache budget includes both output and depth-plane allocations.
The GPU regression covers changed D24/D32S8 pixels and packed half-float colors
while asserting that the resource and descriptor identities remain unchanged.
UI-only refreshes do not retire or invalidate guest texture caches.
Optional CPU profiling includes feedback-color, feedback-depth, format-conversion
and MSAA-expansion scopes to distinguish nested texture preparation costs.

Feedback snapshot contents are invalidated at a guest frame boundary while their
bounded allocation pool survives. The next use copies fresh source pixels with
COPY_DEST/read transitions; it never treats the previous frame as fresh data.
CPU writes still clear the pool, and recorded ownership protects evicted images
until queued work finishes. This retains the existing eight-source/128 MiB limit.
