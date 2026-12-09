// Host test for the daemon's obfuscated string table.
// Verifies every accessor decodes back to the exact plaintext, so the
// obfuscation cannot silently break field discovery.
#include <stdio.h>
#include <string.h>

#include "daemon/Strings.h"

struct Case {
    const char* got;
    const char* want;
};

int main(void) {
    struct Case cases[] = {
        {S_BattleManager(),   "BattleManager"},
        {S_ShowEntity(),      "ShowEntity"},
        {S_m_ShowPlayers(),   "m_ShowPlayers"},
        {S__logicFighter(),   "_logicFighter"},
        {S_m_EntityCampType(), "m_EntityCampType"},
        {S_m_Hp(),            "m_Hp"},
        {S_m_HpMax(),         "m_HpMax"},
        {S_m_ID(),            "m_ID"},
        {S_m_acId(),          "m_acId"},
        {S_metadata_dat(),    "metadata.dat"},
        {S_MLBB(),            "MLBB"},
    };
    int bad = 0;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        int ok = strcmp(cases[i].got, cases[i].want) == 0;
        if (!ok) ++bad;
        printf("%-18s %s", cases[i].want, ok ? "OK" : "MISMATCH -> ");
        if (!ok) printf("got '%s'", cases[i].got);
        printf("\n");
    }
    printf("\n%s\n", bad ? "FAIL" : "ALL STRINGS DECODE CORRECTLY");
    return bad ? 1 : 0;
}