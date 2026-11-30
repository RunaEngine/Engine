# Runa Engine

Engine 2D/3D em C++23, multiplataforma (Windows e Linux). Renderização via **NRI** (NVIDIA Render Interface: Vulkan / D3D12), janela e input via **SDL3**, shaders HLSL compilados em runtime pelo **Slang**, UI de debug com **ImGui**.

## Build

Requer `VCPKG_ROOT` definido (no Linux: `$HOME/.local/share/vcpkg`). Sem ele o `cmake --preset` falha e corrompe o cache do diretório de build.

```bash
export VCPKG_ROOT=$HOME/.local/share/vcpkg
cmake --preset debug                      # Linux → Build/Linux/Debug
cmake --build Build/Linux/Debug -j$(nproc)
./Build/Linux/Debug/Runa
ctest --test-dir Build/Linux/Debug --output-on-failure   # AssetTests + TextureTests, sem janela nem GPU
```

- Alvos: `Runa` (runtime/Sandbox), `RunaImport` (importador de assets, ferramenta), `CookContent` (cozinha `Contents/SourceAssets`), `RunaAssetTests` e `RunaTextureTests`.
- `file(GLOB_RECURSE)` do `Runa` **exclui `Source/Editor/` e `Source/Programs/`**: código de editor/ferramentas nunca entra no executável do runtime.
- Presets: `debug`, `release` (Linux/Make) e `msvc-debug`, `msvc-release` (Visual Studio 2026).
- Dependências de `Thirdparty/` vêm por `FetchContent` com tag fixa (`GIT_TAG`). Ao atualizar uma tag, conferir mudanças de API nos headers baixados em `Build/<OS>/<Config>/_deps/<lib>-src/` antes de alterar o código.
- `Source/Config.hpp` é **gerado** a partir de `Config.hpp.in` — edite só o `.in`.
- `Contents/Resources/` e `Contents/Config/` são copiados para `<dir do executável>/Resources` e `/Config` a cada build; caminhos em runtime usam `GetBaseDir() / "Resources/..."`.
- `Rendering.Validation = true` só valida de verdade se `VK_LAYER_KHRONOS_validation` estiver instalado (pacote `vulkan-validationlayers`); sem ele, só as checagens do próprio NRI rodam e nada avisa.
- Slang precisa de `libslang-glslang` (contém `spirv-opt`) ao lado do executável: manter `SLANG_ENABLE_SLANG_GLSLANG ON` em `Thirdparty/slang/CMakeLists.txt`. Desligar causa `failed to load downstream compiler 'spirv-opt'` em runtime.

## Arquitetura alvo (aprovada)

Modelo em camadas por módulos, no estilo Unreal/O3DE. **Todo código novo e toda refatoração seguem esta estrutura.**

```
Source/
├── Runtime/
│   ├── Core/        # Object, aliases de ponteiro, Logs, Math, Containers, Config, System
│   ├── Platform/    # Window (SDL), Event, Input, Time/Tick, FileSystem
│   ├── RHI/         # API abstrata: RHIDevice, RHIBuffer, RHITexture, RHICommandList...
│   │   └── NRI/     # backend NRI — único lugar que inclui <NRI.h> / usa nri::
│   ├── Renderer/    # Material, Mesh, Camera, Mipmap, ShaderCompiler (Slang), passes, frame loop
│   ├── Asset/       # AssetDocument (dados de CPU), GltfSerializer, AssetManager, handles
│   ├── Scene/       # Entity/Component, Transform, Scene
│   ├── Jobs/        # ThreadPool
│   └── Engine/      # Engine/Application, loop principal, subsistemas
├── Editor/          # ferramentas ImGui (viewer, inspector) e importadores (Editor/Import)
└── Programs/
    ├── AssetImporter/  # RunaImport (já existe)
    └── Sandbox/        # app de teste (hoje: Source/main.cpp)
CMake/               # módulos CMake (Thirdparty.cmake, Content.cmake, helpers)
Contents/            # assets e shaders
Thirdparty/          # dependências externas (não editar código de terceiros)
```

### Regra de dependência

```
Core ← Platform ← RHI ← Renderer ← Scene ← Engine ← Editor / Programs
Core ← Asset   (Asset é só dado de CPU; Renderer e Scene podem incluir Asset)
```

- Uma camada só inclui camadas **à esquerda** dela. Nunca o contrário (ex.: `RHI` não conhece `Renderer`; `Core` não inclui SDL de janela nem NRI).
- Tipos `nri::*` não saem de `Runtime/RHI/NRI/`. Camadas acima falam com interfaces `RHI*`.
- Conceitos de alto nível (câmera, material, mesh, mipmap) pertencem ao `Renderer`, não ao backend.
- `Asset` nunca inclui RHI/Renderer/SDL de janela: é testável sem GPU (`Tests/AssetTests.cpp`).
- `Editor` pode incluir `Asset`/`Core`; o runtime nunca inclui `Editor`. Bibliotecas só de ferramenta (ex.: `basisu_encoder`) só são linkadas em `RunaImport` e nos testes.
- Meta: cada módulo vira uma biblioteca CMake (`Runa::Core`, `Runa::RHI`, ...) linkada só às suas dependências, substituindo o `GLOB_RECURSE` único.

## Estado atual (ponto de partida da migração)

A estrutura ainda **não** segue a arquitetura alvo. Ao mexer nestes arquivos, mover/dividir na direção do alvo quando fizer parte da tarefa; não fazer refatoração grande sem pedir.

| Hoje | Destino |
|---|---|
| `Source/Engine/Core/Object.hpp`, `Runtime/Utils/Logs.hpp`, `Runtime/Utils/System.hpp`, `Runtime/Settings.hpp` | `Runtime/Core/` |
| `Runtime/Event.hpp`, `Runtime/Input.hpp`, `Runtime/Tick.hpp` | `Runtime/Platform/` |
| `Runtime/RHI/RHI.hpp` (840 linhas: janela, swapchain, frame loop, ImGui, câmera, mipmap, streamer) | dividir: janela → `Platform`; device/swapchain/cmd → `RHI/NRI`; frame loop/câmera/material/mipmap → `Renderer`; ImGui → `Editor` |
| `Runtime/RHI/NRI/NRICamera, NRIStandardMaterial, NRIMipmap, NRIShader` | `Runtime/Renderer/` (sobre interfaces RHI) |
| `Runtime/RHI/NRI/NRImGui.hpp` | `Editor/` (ou `Renderer/ImGui`) |
| `Runtime/Io/Handlers.hpp` (é um `Timer`, não I/O) | `Runtime/Platform/` |
| `Runtime/Io/ThreadPool.hpp` | `Runtime/Jobs/` |
| `Source/main.cpp` | `Programs/Sandbox/` |
| `Contents/Content.cmake`, `Thirdparty/Thirdparty.cmake` | `CMake/` |

Código morto conhecido: `Runtime/Render/Node/Mesh.hpp` (inclui `wgpu/` que não existe — só compila porque nada o inclui), `Source/Engine/Engine.hpp/.cpp` (vazios), `Contents/Resources/Shaders/*.vert/.frag/.wgsl` (backends antigos).

### Fluxo do frame (hoje em `RHI::Pool` → render)

1. `ICore.Wait(FrameFence)` para o frame enfileirado.
2. `AcquireNextTexture` no swapchain.
3. `BeginCommandBuffer` → `OnUploadBarrier` (texturas para `COPY_DESTINATION`) → `CmdCopyStreamedData` (se `StreamerCopyBatch != 0`) → `OnBarrier` (mipmaps / barreiras de leitura).
4. Render pass: `OnRender`, depois `OnImgui`.
5. `QueueSubmit` sinalizando `FrameFence = 1 + FrameIndex` → `QueuePresent` → `EndStreamerFrame` → `FrameIndex++`.

Uploads de textura: `NRITexture` usa `IStreamer.StreamTextureData` com o `StreamerCopyBatch` compartilhado do `RHI` (abre o batch se estiver em 0). O batch é consumido no passo 3.

## Configuração (TOML em camadas, estilo `.ini` da Unreal)

`Runtime/Core/Config/Config.hpp` — `GConfig->Get("<Categoria>")` retorna um `ConfigFile` montado de 3 camadas, cada uma sobrescrevendo a anterior:

1. `Contents/Config/Base<Categoria>.toml` — padrões da engine.
2. `Contents/Config/Default<Categoria>.toml` — overrides do projeto.
3. `<SDL_GetPrefPath("Runa", projeto)>/Config/<Categoria>.toml` — overrides do usuário, escritos por `Set()` + `Save()`.

- `Contents/Config/` é copiado para `<exe>/Config/` no build.
- `Set()` só guarda na camada do usuário o que difere das camadas 1+2 (o arquivo do usuário contém apenas overrides).
- Categorias atuais: `Engine` (`[Window]`, `[Rendering]`) e `GameUserSettings` (`[Graphics]`, lido por `GUserSettings->LoadFromConfig()` e salvo em `SaveToConfig()` ao sair).
- Nova opção: adicionar o valor padrão no `Base*.toml` correspondente (com comentário explicando valores válidos), ler com `Get<T>(seção, chave, padrão)` e validar o valor lido.

## Assets (glTF como formato nativo)

O formato de asset da engine é **glTF 2.0**: `.gltf` (JSON + `.bin`) ou `.glb` (binário), à escolha do usuário. Objetos, cenas, mapas e widgets são todos documentos glTF.

- `Runtime/Asset/AssetDocument.hpp`: dados de CPU (`MeshData` com `SubMesh`es, `MaterialData` PBR metallic-roughness, `TextureData`/`ImageData`/`SamplerData`, `NodeData` com TRS + filhos, `SceneData`) e `EAssetType` (Model/Scene/Map/Widget).
- `Runtime/Asset/GltfSerializer.hpp`: `Load` lê qualquer glTF via **cgltf** (só triângulos; Draco não suportado); `Save(path, doc, EGltfFormat)` escreve o JSON com **yyjson** e o binário direto, gravando em `.tmp` + rename.
- **Dados da engine vão em `extras`, sob a chave `"runa"`** (`ASSET_EXTRAS_KEY`). O resto do `extras` é do usuário (ex.: custom properties do Blender) e deve ser preservado. `asset.extras.runa` guarda `type` e `version` (`ASSET_FORMAT_VERSION`, incrementar ao mudar o significado dos extras).
- `extras` são `Json` (`Runtime/Core/Json/Json.hpp`, wrapper de yyjson com caminhos pontuados: `Set("runa.components.X.speed", 1.0)`).
- Primitivas que compartilham accessors de atributos compartilham vértices no `MeshData` (índices dos `SubMesh` são absolutos em `Vertices`).
- Materiais: `runa.shader` (caminho relativo a `Resources/`, padrão `Shaders/Standard.slang`) e `runa.params` são **retirados do `extras`** no load para `MaterialData::Shader`/`Params` e devolvidos no save.
- Imagens: externas (`Uri` relativo a `AssetDocument::SourceDirectory`) ou embutidas (`Data` + `MimeType`). Ao salvar `.glb`, imagens externas são embutidas; ao salvar `.gltf` em outra pasta, são copiadas mantendo o caminho relativo.
- `extensionsRequired` não suportada faz o `Load` falhar (só `KHR_mesh_quantization` é aceita). `KHR_texture_transform` e `TEXCOORD_1+` são ignorados com aviso.
- Todo campo novo do documento precisa: leitura em `Load`, escrita em `Save`, checagem em `Validate` e um caso de round-trip em `Tests/AssetTests.cpp`.
- Planejado: cenas/mapas com componentes em `extras`, widgets.

### Texturas KTX2 / Basis Universal (`KHR_texture_basisu`)

- `TextureData::BasisuImageIndex` = imagem KTX2 da extensão; `ImageIndex` = `source` PNG/JPEG (fallback opcional). O `Save` escreve `extensionsUsed` e, se alguma textura não tiver fallback, `extensionsRequired`.
- **Encoder (só ferramenta)**: `Source/Editor/Import/TextureCompressor.hpp` (`CompressDocument`): UASTC por padrão (ETC1S opcional), mips gerados, zstd; base color/emissive como sRGB, o resto linear; mesma imagem+espaço de cor+wrap comprimida uma vez; imagens sem uso são removidas.
- **Decoder (runtime)**: `Runtime/Asset/Ktx2Decoder.hpp` transcodifica para **BC7** se o device suportar (`GetFormatSupport`), senão RGBA8; `NRITexture::InitFromMips` sobe a cadeia pronta. Se o KTX2 falhar e houver fallback, usa o PNG/JPEG.
- `Thirdparty/basisu`: só as fontes são baixadas (o CMake deles altera flags globais); `basisu_transcoder` (runtime, usa o zstd do vcpkg) e `basisu_encoder` (ferramentas, com zstd próprio, sempre `-O2`). Ambos C++17. **Nunca linkar os dois no mesmo executável.**

### Cozinha de conteúdo (`Contents/Cook.cmake`)

- `RunaImport <in.gltf|glb> <out.gltf|glb> [--etc1s] [--quality 0-100] [--effort 0-10] [--keep-fallback]`.
- Fontes em `Contents/SourceAssets/` → `cook_gltf(<fonte> <saída> [arquivos de que depende])` gera `<build>/Cooked/<saída>`, copiado para `<exe>/Resources/Cooked/`. Recozinha quando a fonte, as dependências listadas ou o `RunaImport` mudam.
- O Sandbox carrega `Resources/Cooked/Floor.glb` (de `SourceAssets/Floor.gltf` + `Resources/Textures/UVCheck.png`); se faltar, monta o chão em código.

## Renderização de modelos e materiais

- `Runtime/Renderer/ModelRenderer.hpp`: `CreateModel(SharedPtr<const AssetDocument>)` → `RenderModel` (buffers por `MeshData`, um `NRIStandardMaterial` por `MaterialData`, material padrão glTF para submeshes sem material). `Draw` percorre a cena e desenha cada nó com **sua própria matriz** (root constants), opacos/mask primeiro e blend por último (sem ordenação por profundidade ainda). `RenderModel::Transform` posiciona o modelo inteiro.
- O `ModelRenderer` também cuida das barreiras de upload das texturas que criou: ligar `RecordUploadBarriers` em `OnUploadBarrier`, `RecordBarriers` em `OnBarrier` e `OnGraphicsSettingsChanged` no callback de mesmo nome do `RHI`.
- `Contents/Resources/Shaders/Standard.slang` define o **layout obrigatório de todo shader de material** (o `NRIStandardMaterial` monta o pipeline layout correspondente):
  - `space0`: `b0` `MaterialParams`, `t1..t5` (base color, metallic-roughness, normal, occlusion, emissive), `s6..s10` um sampler por textura.
  - `space1`: `b0` `CameraData` (`ViewProj`, `Position`).
  - root constants (`[[vk::push_constant]]`, `space2`): `ObjectData` (`Model`, `NormalMatrix`), 128 bytes — não aumentar (limite mínimo do Vulkan).
  - Structs C++ espelho: `NRIMaterialParams`, `NRIObjectConstants` (`NRIStandardMaterial.hpp`) e `CameraData` (`NRICamera.hpp`); mudar um lado exige mudar o outro.
- Cor: texturas são `RGBA8_UNORM` e o swapchain é UNORM, então o shader decodifica sRGB (base color, emissive) e codifica a saída em sRGB manualmente.
- Normal map sem tangentes: o shader monta o TBN por derivadas de tela.
- Luz ainda fixa no shader (direcional + ambiente) até existirem componentes de luz. `runa.params` é preservado mas ainda não chega ao shader.
- Texturas novas (`InitFromMemory`/`InitFromPixels`) sobem a cadeia de mips gerada na CPU (`InitFromMips` sobe mips prontos, ex. BC7 do KTX2); o caminho de mips na GPU (`NRIMipmap`) só é usado pelo `NRITexture::Init(path, ..., true)` legado.

## Convenções de código

- C++23, `#pragma once`, quase tudo header-only (`.hpp`); `.cpp` só quando necessário.
- **Nomes**: classes, métodos e membros públicos/privados em `PascalCase` (`FrameIndex`, `CreateSampler()`); variáveis locais e parâmetros em `camelCase`.
- Prefixos: `G` para globais/singletons (`GUserSettings`, `GInput`, `GEvent`, `GCamera`), `E` para enums (`EMSAACount`), `I` para tabelas de interface NRI (`ICore`, `IStreamer`), `b` para membros booleanos (`bIsDirty`). Valores de enum em `UPPER_SNAKE` (`MSAA_4X`).
- Classes de engine herdam `Object` (não copiável, movível). Use `UniquePtr`/`SharedPtr`/`MakeUnique`/`MakeShared` de `Object.hpp`, não `std::` direto.
- Ciclo de vida: `Init(...)` retorna `bool`, `Deinit()` libera recursos e é chamado pelo destrutor; `Init` chama `Deinit` primeiro para ser re-invocável.
- Erros: `Logs::Error/Log/Success` (printf-style). Não usar exceções para fluxo normal.
- Includes do projeto relativos a `Source/` (`#include "Runtime/RHI/RHI.hpp"`).
- Shaders em `Contents/Resources/Shaders/`: `.slang` é compilado como Slang, o resto como HLSL; entry points `vs_main`/`fs_main`/`cs_main`. Declarar `register(...)` **e** `[[vk::binding(n, space)]]` para recursos UAV. `vkBindingOffsets` não é configurado, então `register(uN)` → binding N.
- `NRIShader` mantém uma `slang::IGlobalSession` estática: nunca chamar `release()` nela.
