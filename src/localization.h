#pragma once

#define LOC_LIST(X) \
X(LocKey_List, L"Games list", L"Список игр", L"游戏列表") \
X(LocKey_Site, L"Website ↗", L"Сайт ↗", L"官方网站 ↗") \
X(LocKey_Updated, L"Updated:", L"Обновлено:", L"已更新：") \
X(LocKey_Version, L"Game version:", L"Версия игры:", L"游戏版本：") \
X(LocKey_FeatList, L"Explore full features list ↗", L"Полный список функций ↗", L"查看完整功能列表 ↗") \
X(LocKey_Mods, L"Game mods", L"Игровые модификации", L"游戏模组") \
X(LocKey_NotRunning, L"Not running", L"Не запущена", L"未运行") \
X(LocKey_Load, L"Load", L"Загрузить", L"加载") \
X(LocKey_Loaded, L"Loaded", L"Загружено", L"已加载") \
X(LocKey_Beta, L"BETA", L"БЕТА", L"测试版") \
X(LocKey_Free, L"FREE", L"БЕСПЛАТНО", L"免费") \

enum LocKey
{
#define X(key, en, ru, ch) key,
    LOC_LIST(X)
#undef X
    LocKey_Count
};

enum Lang
{
    Lang_Eng,
    Lang_Ru,
    Lang_Ch,
    Lang_Count
};

inline constexpr Hax::WStringView g_LocDict[Lang_Count][LocKey_Count] = 
{
    {
#define X(key, en, ru, ch) en,
        LOC_LIST(X)
#undef X
    },
    {
#define X(key, en, ru, ch) ru,
        LOC_LIST(X)
#undef X
    },
    {
#define X(key, en, ru, ch) ch,
        LOC_LIST(X)
#undef X
    }
};

inline int g_Lang;