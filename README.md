# Aion Diablo Mod (DevilutionX)

Mod pessoal/lab para o Diablo (DevilutionX) que adiciona conversa livre com NPCs dentro do jogo.

## O que faz

- Adiciona a opção **"Falar livremente"** no diálogo dos NPCs (menu de conversa).
- Abre um prompt de texto no jogo para o jogador escrever em qualquer idioma.
- O NPC responde no idioma do jogador (LLM local via Ollama).
- Memória histórica por NPC (persistida em arquivo local).
- Ações seguras dentro do jogo:
  - **Pepin**: cura o jogador.
  - **Cain**: identifica 1 item mágico não identificado.
  - **Griswold**: entrega 1 poção de cura (ação segura de forja).
- Outras intenções (quest/equipamento/interação NPC-NPC) ficam registradas como narrativa/ação sugerida, sem mutação insegura de estado.

## Arquitetura

- Base: `diasurgical/devilutionX` (integração feita sobre o `master` no momento do build).
- Código do mod: `Source_aion/aion_chat.hpp` e `Source_aion/aion_chat.cpp`.
- Integração UI/jogo: alterações em `Source/stores.cpp`, `Source/stores.h`, `Source/diablo.cpp`, `Source/CMakeLists.txt`, `CMakeLists.txt` (ver `aion-chat.patch`).
- LLM local: `POST http://127.0.0.1:11434/api/generate` (modelo padrão `qwen3.5:4b`), via WinHTTP.
- Execução assíncrona (thread) para não travar o loop do jogo.

## Requisitos

- Windows (build testado com MSVC/Visual Studio + CMake + vcpkg).
- Dados originais do Diablo (`DIABDAT.MPQ`) — **não distribuídos aqui**.
- Ollama rodando localmente com o modelo `qwen3.5:4b` (ou ajuste no código).

## Como aplicar

1. Clone o DevilutionX:
   ```bash
   git clone https://github.com/diasurgical/devilutionX.git
   cd devilutionX
   ```
2. Aplique o patch:
   ```bash
   git apply /caminho/para/aion-chat.patch
   ```
3. Copie o módulo:
   ```bash
   cp -r /caminho/para/Source_aion ./Source/aion
   ```
4. Configure/compile (Windows, vcpkg):
   ```powershell
   cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows-static -DBUILD_TESTING=OFF -DNONET=ON -DDISABLE_ZERO_TIER=ON -DDEVILUTIONX_SYSTEM_LIBSODIUM=OFF
   cmake --build build-win --config Release -j 6
   ```

## Como rodar

```powershell
.\build-win\Release\devilutionx.exe --data-dir "C:\Program Files (x86)\GOG Galaxy\Games\Diablo"
```

Dentro do jogo: fale com um NPC -> **Falar livremente** -> **Escrever mensagem**.

## Memória

Histórico por NPC salvo em:
`%APPDATA%\diasurgical\devilution\aion_chat\memory_<npc>.jsonl`

## Limites / notas

- Mod de laboratório/pessoal. Não redistribui assets da Blizzard.
- O LLM é local; sem custo por token/API.
- Respostas podem variar (temperatura > 0) — guardrail por prompt/perfil do NPC.
- Ações de engine além das 3 seguras listadas são intencionais (não executadas) para evitar corromper estado/quests.

## Licença

Patch/código deste mod para uso pessoal/lab. O projeto base (DevilutionX) tem licença própria — verifique antes de redistribuir binários.
