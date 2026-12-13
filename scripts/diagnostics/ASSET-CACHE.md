# Reutilização automática dos arquivos extraídos

`gameplay.py` usa por padrão `build-native-d3d12/test-assets`. Basta repetir o
comando de teste habitual; não é mais necessário localizar uma rodada e passar
`--reuse-run` em cada teste.

- O firmware é armazenado uma vez por SHA-256 do PUP, independentemente do jogo.
- Cada jogo é armazenado uma vez por SHA-256 do PKG. Outro PKG recebe outra entrada.
- Na primeira execução, o núcleo extrai os arquivos. Depois que o processo termina,
  o script publica apenas extrações concluídas em diretórios temporários e renomeia
  atomicamente. Se a extração falhar, ela não é publicada.
- Rodadas seguintes validam os hashes dos arquivos extraídos e copiam os dados
  para um perfil privado. Não há hardlinks: alterações da rodada não modificam o
  cache. Isso elimina a descompactação repetida; a cópia e a leitura de validação
  continuam necessárias.
- Configurações, saves, licenças e caches de shaders não entram nesse cache de
  assets. `--warm-cache-run` continua disponível separadamente para shaders/LLVM.
- Um `--reuse-run` explícito com o mesmo PUP e PKG também alimenta o cache,
  aproveitando uma extração anterior sem extraí-la novamente. Essa opção mantém
  seu comportamento anterior de copiar o perfil completo.
- O executável indicado por `--executable`, seu MAP e as DLLs, fontes e ícones de
  `--runtime` são copiados novamente para o diretório novo de cada teste. Portanto,
  atualizações das fontes de runtime são usadas sem reaproveitar binários antigos.
  `--build-command` continua permitindo compilar antes dessa cópia; sem essa opção,
  o script usa os binários já compilados informados no comando.

Use `--asset-cache D:\RPCS3-TestAssets` para escolher outro local. Cache corrompido
provoca erro explícito, evitando resultados silenciosamente incorretos; preserve
a entrada para diagnóstico ou escolha um diretório novo para recriá-la.

`summary.json` registra o local, se cada asset foi reutilizado ou precisava de
extração, e se uma nova entrada foi publicada. O terminal mostra `ASSET_FIRMWARE`
e `ASSET_GAME`. Os hashes do executável e das DLLs continuam registrados.

Os testes continuam em desktop privado, com controle virtual, sem instalar MSIX
ou certificado e sem interferência do teclado/mouse físico.

Regressão dos scripts:

```powershell
Set-Location scripts/diagnostics
C:/Users/rodri/miniconda3/python.exe -m unittest test_asset_cache test_gameplay_config test_compare_presentation test_diagnostics test_performance_summary test_performance_visual_review test_renderer_profile
```
