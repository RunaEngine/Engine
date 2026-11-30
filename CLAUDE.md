# Runa Engine

Engine 2D/3D em C++23, multiplataforma (Windows e Linux). Renderização via **NRI** (NVIDIA Render Interface: Vulkan / D3D12), janela e input via **SDL3**, shaders HLSL compilados em runtime pelo **Slang**, UI de debug com **ImGui**.

## Build

Requer `VCPKG_ROOT` definido (no Linux: `$HOME/.local/share/vcpkg`). Sem ele o `cmake --preset` falha e corrompe o cache do diretório de build.

```bash
export VCPKG_ROOT=$HOME/.local/share/vcpkg
cmake --preset debug                      # Linux → Build/Linux/Debug
cmake --build Build/Linux/Debug -j$(nproc)
./Build/Linux/Debug/Runa
```

- Presets: `debug`, `release` (Linux/Make) e `msvc-debug`, `msvc-release` (Visual Studio 2026).
- Dependências de `Thirdparty/` vêm por `FetchContent` com tag fixa (`GIT_TAG`). Ao atualizar uma tag, conferir mudanças de API nos headers baixados em `Build/<OS>/<Config>/_deps/<lib>-src/` antes de alterar o código.
- `Source/Config.hpp` é **gerado** a partir de `Config.hpp.in` — edite só o `.in`.
- `Contents/Resources/` e `Contents/Config/` são copiados para `<dir do executável>/Resources` e `/Config` a cada build; caminhos em runtime usam `GetBaseDir() / "Resources/..."`.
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
│   ├── Asset/       # importação (cgltf, stb), AssetManager, handles
│   ├── Scene/       # Entity/Component, Transform, Scene
│   ├── Jobs/        # ThreadPool
│   └── Engine/      # Engine/Application, loop principal, subsistemas
├── Editor/          # ferramentas ImGui (viewer, inspector)
└── Programs/
    └── Sandbox/     # app de teste (hoje: Source/main.cpp)
CMake/               # módulos CMake (Thirdparty.cmake, Content.cmake, helpers)
Contents/            # assets e shaders
Thirdparty/          # dependências externas (não editar código de terceiros)
```

### Regra de dependência

```
Core ← Platform ← RHI ← Renderer ← Asset / Scene ← Engine ← Editor / Programs
```

- Uma camada só inclui camadas **à esquerda** dela. Nunca o contrário (ex.: `RHI` não conhece `Renderer`; `Core` não inclui SDL de janela nem NRI).
- Tipos `nri::*` não saem de `Runtime/RHI/NRI/`. Camadas acima falam com interfaces `RHI*`.
- Conceitos de alto nível (câmera, material, mesh, mipmap) pertencem ao `Renderer`, não ao backend.
- Meta: cada módulo vira uma biblioteca CMake (`Runa::Core`, `Runa::RHI`, ...) linkada só às suas dependências, substituindo o `GLOB_RECURSE` único.

## Estado atual (ponto de partida da migração)

A estrutura ainda **não** segue a arquitetura alvo. Ao mexer nestes arquivos, mover/dividir na direção do alvo quando fizer parte da tarefa; não fazer refatoração grande sem pedir.

| Hoje | Destino |
|---|---|
| `Source/Engine/Core/Object.hpp`, `Runtime/Utils/Logs.hpp`, `Runtime/Utils/System.hpp`, `Runtime/Settings.hpp` | `Runtime/Core/` |
| `Runtime/Event.hpp`, `Runtime/Input.hpp`, `Runtime/Tick.hpp` | `Runtime/Platform/` |
| `Runtime/RHI/RHI.hpp` (840 linhas: janela, swapchain, frame loop, ImGui, câmera, mipmap, streamer) | dividir: janela → `Platform`; device/swapchain/cmd → `RHI/NRI`; frame loop/câmera/material/mipmap → `Renderer`; ImGui → `Editor` |
| `Runtime/RHI/NRI/NRICamera, NRIMaterial, NRIMesh, NRIMipmap, NRIShader` | `Runtime/Renderer/` (sobre interfaces RHI) |
| `Runtime/RHI/NRI/NRImGui.hpp` | `Editor/` (ou `Renderer/ImGui`) |
| `Runtime/Io/Import.hpp`, `Runtime/Io/Handlers.hpp` | `Runtime/Asset/` |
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

## Convenções de código

- C++23, `#pragma once`, quase tudo header-only (`.hpp`); `.cpp` só quando necessário.
- **Nomes**: classes, métodos e membros públicos/privados em `PascalCase` (`FrameIndex`, `CreateSampler()`); variáveis locais e parâmetros em `camelCase`.
- Prefixos: `G` para globais/singletons (`GUserSettings`, `GInput`, `GEvent`, `GCamera`), `E` para enums (`EMSAACount`), `I` para tabelas de interface NRI (`ICore`, `IStreamer`), `b` para membros booleanos (`bIsDirty`). Valores de enum em `UPPER_SNAKE` (`MSAA_4X`).
- Classes de engine herdam `Object` (não copiável, movível). Use `UniquePtr`/`SharedPtr`/`MakeUnique`/`MakeShared` de `Object.hpp`, não `std::` direto.
- Ciclo de vida: `Init(...)` retorna `bool`, `Deinit()` libera recursos e é chamado pelo destrutor; `Init` chama `Deinit` primeiro para ser re-invocável.
- Erros: `Logs::Error/Log/Success` (printf-style). Não usar exceções para fluxo normal.
- Includes do projeto relativos a `Source/` (`#include "Runtime/RHI/RHI.hpp"`).
- Shaders: HLSL em `Contents/Resources/Shaders/`, entry points `vs_main`/`fs_main`/`cs_main`. Declarar `register(...)` **e** `[[vk::binding(n, space)]]` para recursos UAV. `vkBindingOffsets` não é configurado, então `register(uN)` → binding N.
- `NRIShader` mantém uma `slang::IGlobalSession` estática: nunca chamar `release()` nela.
