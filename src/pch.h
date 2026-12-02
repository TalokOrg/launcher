#pragma once

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <TlHelp32.h>
#include <shellapi.h>
//#include <bcrypt.h>
//#include <winhttp.h>
#include <shlwapi.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <shlobj.h>
#include <wininet.h>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
//#pragma comment(lib, "bcrypt.lib")
//#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "wininet.lib")

#include <string>
#include <vector>
#include <thread>
#include <cstdio>

//#include <third_party/json.h>
#include <third_party/cJSON.h>
#include <third_party/haxsdk/gui/hax_gui_dx11.h>