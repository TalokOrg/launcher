#pragma once

#include <string>
#include <vector>

enum class CheatState
{
    NotRunning,
    ReadyToLoad,
    Loading,
    Loaded
};

struct CheatData
{
    size_t Icon;
    std::string Id;
    std::wstring GameName;
    std::wstring ProcName;
    std::wstring Version;
    std::wstring LastUpd;
    std::wstring IconLink;
    std::wstring Tags;
    CheatState State;
    bool Free, Beta;
};

inline std::vector<CheatData> g_Cheats;