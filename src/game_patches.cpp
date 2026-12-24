// Values of the runtime-selectable game patches (src/game_patches.h).
// Como os patches de jogo funcionam:
//   config/game_patches.json lista instrucoes do jogo original a trocar.
//   tools/apply_game_patches.py reescreve essas instrucoes no codigo
//   gerado (generated/) para algo como:
//     if (OrochiGamePatches::widescreen) { <versao 16:9> } else { <original> }
//   Este arquivo so define os valores dessas chaves ao abrir o jogo.
#include "game_patches.h"

#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace
{
    // environmentFlag: true se a variavel existir e nao for vazia nem "0".
    // Exemplos: OROCHI_WIDESCREEN=1 -> true; =0 -> false; ausente -> false.
    bool environmentFlag(const char *name)
    {
        const char *value = std::getenv(name);
        return value && *value && *value != '0';
    }
}

namespace OrochiGamePatches
{
    // widescreen: comeca pelo ambiente; applyOrochiSettings troca pelo valor
    // do Setup (aspect=16:9) se OROCHI_WIDESCREEN nao foi definida.
    // fixedFieldOffset: ligado por padrao (tira o tremor de meia linha);
    // OROCHI_FIELD_OFFSET=1 volta ao comportamento original do PS2.
    bool widescreen = environmentFlag("OROCHI_WIDESCREEN");
    bool fixedFieldOffset = !environmentFlag("OROCHI_FIELD_OFFSET");
    // sharpFrameCopy: ligado por padrao. Nos menus o jogo copia a imagem duas vezes
    // com meia linha de diferenca (filtro contra tremulacao de TV), o que no PC
    // duplica letras e botoes. OROCHI_TV_FILTER=1 volta ao original.
    bool sharpFrameCopy = !environmentFlag("OROCHI_TV_FILTER");
    // pal60: so tem efeito no build europeu; ligado por padrao (60 Hz como a versao USA).
    // OROCHI_50HZ=1 mantem o jogo PAL original (50 Hz).
    bool pal60 = !environmentFlag("OROCHI_50HZ");

    // wideHitMarks: ligado por draw_distance.cpp quando ha mais corpos de soldado que no
    // original; da a cada corpo uma marca so dele em cada golpe.
    bool wideHitMarks = false;

    // enabledAt: so usada em builds de diagnostico (tools/bisect_pal60.py). Le
    // OROCHI_PAL60_RANGES uma vez: "1012d0-200000,250000-260000" (hex, fim exclusivo).
    bool enabledAt(unsigned address)
    {
        static const std::vector<std::pair<unsigned, unsigned>> ranges = []
        {
            std::vector<std::pair<unsigned, unsigned>> parsed;
            const char *text = std::getenv("OROCHI_PAL60_RANGES");
            if (!text || !*text)
                return parsed;
            std::string all(text);
            size_t at = 0;
            while (at < all.size())
            {
                const size_t comma = all.find(',', at);
                const std::string item = all.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
                const size_t dash = item.find('-');
                if (dash != std::string::npos)
                    parsed.emplace_back(unsigned(std::stoul(item.substr(0, dash), nullptr, 16)),
                                        unsigned(std::stoul(item.substr(dash + 1), nullptr, 16)));
                if (comma == std::string::npos)
                    break;
                at = comma + 1;
            }
            if (parsed.empty())
                parsed.emplace_back(0u, 0u); // set but empty: everything off
            return parsed;
        }();
        if (ranges.empty())
            return true;
        for (const auto &range : ranges)
            if (address >= range.first && address < range.second)
                return true;
        return false;
    }
}
