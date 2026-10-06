#include "pch.h"

#include "db.h"
#include "localization.h"

constexpr int VERSION = 271002;

extern void SetupWindow();
extern void RenderWindow();

enum class Module
{
    None,
    WinHttp
};

static void AssertWinHttp(BOOL success)
{
    if (success) return;

    DWORD err = GetLastError();
    wchar_t buf[512]{};

    FormatMessageW(
        FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS | FORMAT_MESSAGE_FROM_HMODULE,
        GetModuleHandleW(L"winhttp.dll"),
        err,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        buf,
        ARRAYSIZE(buf),
        nullptr
    );

    // Формируем итоговую строку для пользователя
    std::wstring message = buf;
    if (message.empty()) {
        message = L"Critical error with code: " + std::to_wstring(err);
    }

    MessageBoxW(NULL, message.c_str(), L"Critical error", MB_OK | MB_ICONERROR);

    std::exit(static_cast<int>(err));
}

// Функция для выполнения HTTPS GET запроса
std::string PerformanceHttpsGet(const std::wstring& server, const std::wstring& path) 
{
    std::string response;
    DWORD lastError = ERROR_SUCCESS;

    // 1. Инициализация WinHTTP сессии
    HINTERNET hSession = WinHttpOpen(L"TalokUpdater/1.0", 
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, 
        WINHTTP_NO_PROXY_NAME, 
        WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession)
        return {};

    BOOL bSetTimeouts = WinHttpSetTimeouts(hSession, 1500, 2000, 1000, 3000);
    AssertWinHttp(bSetTimeouts);

    HINTERNET hConnect = WinHttpConnect(hSession, server.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (hConnect) 
    {
        HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path.c_str(), 
            NULL, WINHTTP_NO_REFERER, 
            WINHTTP_DEFAULT_ACCEPT_TYPES, 
            WINHTTP_FLAG_SECURE);
        if (hRequest) {

            // Важно для GitHub: разрешаем автоматический редирект для HTTPS
            DWORD dwOption = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
            WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &dwOption, sizeof(dwOption));

            // 4. Отправка запроса и получение ответа
            if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(hRequest, NULL)) {

                // 5. Чтение потока данных
                DWORD dwSize = 0;
                do {
                    if (!WinHttpQueryDataAvailable(hRequest, &dwSize)) {
                        lastError = GetLastError(); // Ошибка при проверке доступных данных
                        break;
                    }
                    if (dwSize == 0) break; // Данные закончились успешно

                    std::vector<char> buffer(dwSize);
                    DWORD dwDownloaded = 0;

                    if (WinHttpReadData(hRequest, buffer.data(), dwSize, &dwDownloaded)) {
                        response.append(buffer.data(), dwDownloaded);
                    } else {
                        lastError = GetLastError(); // Ошибка при чтении данных
                        break;
                    }
                } while (dwSize > 0);
            } else {
                lastError = GetLastError(); // Ошибка отправки или получения ответа (хэндлы еще живы)
            }
            WinHttpCloseHandle(hRequest);
        } else {
            lastError = GetLastError();
        }
        WinHttpCloseHandle(hConnect);
    } else {
        lastError = GetLastError();
    }
    WinHttpCloseHandle(hSession);

    // Если произошел сбой, очищаем недогруженную строку
    if (lastError != ERROR_SUCCESS) 
        return {};

    return response;
}

static void AssertWin32(BOOL success)
{
    if (success) return;

    DWORD err = GetLastError();
    wchar_t buf[512]{};

    FormatMessageW(
        FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        err,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        buf,
        ARRAYSIZE(buf),
        nullptr
    );

    // Формируем итоговую строку для пользователя
    std::wstring message = buf;
    if (message.empty()) {
        message = L"Critical error with code: " + std::to_wstring(err);
    }

    MessageBoxW(NULL, message.c_str(), L"Critical error", MB_OK | MB_ICONERROR);

    std::exit(static_cast<int>(err));
}

std::vector<char> DownloadBytes(const std::wstring& server, const std::wstring& path, IProgressDialog* pDlg = nullptr) 
{
    std::vector<char> output;

    HINTERNET hSession = WinHttpOpen(L"TalokUpdater/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    AssertWinHttp(hSession != nullptr);

    BOOL bSetTimeouts = WinHttpSetTimeouts(hSession, 1500, 2000, 1000, 3000);
    AssertWinHttp(bSetTimeouts);

    HINTERNET hConnect = WinHttpConnect(hSession, server.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    AssertWinHttp(hConnect != nullptr);

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path.c_str(), NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    AssertWinHttp(hRequest != nullptr);

    DWORD dwOption = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &dwOption, sizeof(dwOption));

    BOOL bSend = WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    AssertWinHttp(bSend);

    BOOL bResponse = WinHttpReceiveResponse(hRequest, NULL);
    AssertWinHttp(bResponse);

    DWORD dwContentLength = 0;
    DWORD dwSizeOfHeader = sizeof(dwContentLength);
    BOOL bHasLength = WinHttpQueryHeaders(hRequest, 
        WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, 
        WINHTTP_HEADER_NAME_BY_INDEX, 
        &dwContentLength, 
        &dwSizeOfHeader, 
        WINHTTP_NO_HEADER_INDEX);

    constexpr DWORD MAX_SAFE_SIZE = 500 * 1024 * 1024; 
    if (bHasLength && dwContentLength > 0 && dwContentLength < MAX_SAFE_SIZE)
        output.reserve(dwContentLength);

    DWORD dwTotalDownloaded = 0;
    while (true)
    {
        if (pDlg && pDlg->HasUserCancelled())
        {
            output.clear();
            break;
        }

        DWORD dwAvailable = 0;
        BOOL bQuery = WinHttpQueryDataAvailable(hRequest, &dwAvailable);
        AssertWinHttp(bQuery); // Упадет ТОЛЬКО если bQuery == FALSE

        if (dwAvailable == 0)
            break;

        size_t currentSize = output.size();
        output.resize(currentSize + dwAvailable);

        DWORD dwDownloaded = 0;
        BOOL bRead = WinHttpReadData(hRequest, &output[currentSize], dwAvailable, &dwDownloaded);
        AssertWinHttp(bRead);

        dwTotalDownloaded += dwDownloaded;
        if (dwDownloaded < dwAvailable) {
            output.resize(currentSize + dwDownloaded);
        }

        if (pDlg && dwContentLength > 0) {
            pDlg->SetProgress64(dwTotalDownloaded, dwContentLength);
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    return output;
}

struct AuthResponse {
    std::string gamesJson;
    std::vector<char> dllBytes;
    bool success = false;
};
static AuthResponse g_Auth;
static Hax::LogFile g_Logger;

static bool IsRussianIP() 
{
    auto response = DownloadBytes(L"ipinfo.io", L"/country", 0);
    HAX_PANIC(!response.empty(), &g_Logger, L"%zu: Empty response", HAX_LINE);

    std::string countryCode(response.begin(), response.end());

    if (!countryCode.empty() && countryCode.back() == '\n') countryCode.pop_back();
    if (!countryCode.empty() && countryCode.back() == '\r') countryCode.pop_back();

    countryCode.erase(std::remove(countryCode.begin(), countryCode.end(), ' '), countryCode.end());

    Hax::Log(g_Logger, L"Country code: [%hs]\n", countryCode.c_str());

    return (countryCode == "RU");
}

class HttpHandle {
private:
    HINTERNET m_handle = nullptr;
public:
    HttpHandle() = default;
    explicit HttpHandle(HINTERNET h) : m_handle(h) {}
    ~HttpHandle() { Close(); }

    HttpHandle(const HttpHandle&) = delete;
    HttpHandle& operator=(const HttpHandle&) = delete;

    HttpHandle(HttpHandle&& other) noexcept : m_handle(other.m_handle) { other.m_handle = nullptr; }
    HttpHandle& operator=(HttpHandle&& other) noexcept {
        if (this != &other) { Close(); m_handle = other.m_handle; other.m_handle = nullptr; }
        return *this;
    }

    void Close() { if (m_handle) { WinHttpCloseHandle(m_handle); m_handle = nullptr; } }
    bool IsValid() const { return m_handle != nullptr; }
    operator HINTERNET() const { return m_handle; }
};

AuthResponse PerformAuth(const std::wstring& server) {
    AuthResponse authResult;

    // 1. Open session
    HttpHandle hSession(WinHttpOpen(L"TalokLauncher/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    AssertWinHttp(hSession.IsValid());

    BOOL bSetTimeouts = WinHttpSetTimeouts(hSession, 1500, 2000, 1000, 3000);
    AssertWinHttp(bSetTimeouts);

    // 2. Connect to server
    HttpHandle hConnect(WinHttpConnect(hSession, server.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
    AssertWinHttp(hConnect.IsValid());

    // 3. Create request
    HttpHandle hRequest(WinHttpOpenRequest(hConnect, L"GET", L"/auth", NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    AssertWinHttp(hRequest.IsValid());

    // 4. Send request
    BOOL bSend = WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    AssertWinHttp(bSend);

    // 5. Receive response
    BOOL bResponse = WinHttpReceiveResponse(hRequest, NULL);
    AssertWinHttp(bResponse);

    // 6. Query Content-Type header
    wchar_t szContentType[256] = { 0 };
    DWORD dwBufSize = sizeof(szContentType);
    BOOL bQueryHeader = WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_TYPE, WINHTTP_HEADER_NAME_BY_INDEX, szContentType, &dwBufSize, WINHTTP_NO_HEADER_INDEX);
    AssertWinHttp(bQueryHeader);

    std::wstring ctStr(szContentType);
    size_t boundPos = ctStr.find(L"boundary=");
    if (boundPos == std::wstring::npos) {
        MessageBoxW(NULL, L"The server returned an invalid data format (missing multipart boundary).", L"Critical Error", MB_OK | MB_ICONERROR);
        std::exit(ERROR_INVALID_DATA);
    }

    // Extract boundary string
    std::wstring wBoundary = ctStr.substr(boundPos + 9);
    int cbBoundary = WideCharToMultiByte(CP_UTF8, 0, wBoundary.c_str(), -1, NULL, 0, NULL, NULL);
    std::string boundary(cbBoundary - 1, 0);
    WideCharToMultiByte(CP_UTF8, 0, wBoundary.c_str(), -1, &boundary[0], cbBoundary, NULL, NULL);

    std::string startBoundary = "--" + boundary;
    std::string endBoundary = "--" + boundary + "--";

    // 7. Download multipart response directly to memory (без промежуточных векторов)
    std::vector<char> rawData;
    while (true) {
        DWORD dwAvailable = 0;
        BOOL bQueryData = WinHttpQueryDataAvailable(hRequest, &dwAvailable);
        AssertWinHttp(bQueryData);

        if (dwAvailable == 0) break; // Сбор данных завершен

        size_t currentSize = rawData.size();
        rawData.resize(currentSize + dwAvailable);

        DWORD dwDownloaded = 0;
        BOOL bRead = WinHttpReadData(hRequest, &rawData[currentSize], dwAvailable, &dwDownloaded);
        AssertWinHttp(bRead);

        if (dwDownloaded < dwAvailable) {
            rawData.resize(currentSize + dwDownloaded);
        }
    }

    // Хэндлы hRequest, hConnect, hSession закроются сами при выходе из зоны видимости,
    // так как данные уже скачаны в вектор rawData. Парсим их:
    std::string dataStr(rawData.begin(), rawData.end());

    size_t part1Pos = dataStr.find(startBoundary);
    if (part1Pos == std::string::npos) {
        MessageBoxW(NULL, L"Authentication failed: server response structure is corrupted.", L"Critical Error", MB_OK | MB_ICONERROR);
        std::exit(ERROR_INVALID_DATA);
    }

    size_t part2Pos = dataStr.find(startBoundary, part1Pos + startBoundary.length());
    size_t endPos = dataStr.find(endBoundary);

    if (part2Pos == std::string::npos || endPos == std::string::npos) {
        MessageBoxW(NULL, L"Authentication failed: missing required update components.", L"Critical Error", MB_OK | MB_ICONERROR);
        std::exit(ERROR_INVALID_DATA);
    }

    // --- Parse Part 1 (JSON Metadata) ---
    size_t jsonHeaderEnd = dataStr.find("\r\n\r\n", part1Pos);
    if (jsonHeaderEnd != std::string::npos && jsonHeaderEnd < part2Pos) {
        jsonHeaderEnd += 4;
        size_t jsonLength = part2Pos - jsonHeaderEnd - 2;
        authResult.gamesJson = dataStr.substr(jsonHeaderEnd, jsonLength);
    } else {
        MessageBoxW(NULL, L"Authentication failed: unable to read metadata.", L"Critical Error", MB_OK | MB_ICONERROR);
        std::exit(ERROR_INVALID_DATA);
    }

    // --- Parse Part 2 (Binary DLL File) ---
    size_t dllHeaderEnd = dataStr.find("\r\n\r\n", part2Pos);
    if (dllHeaderEnd != std::string::npos && dllHeaderEnd < endPos) {
        dllHeaderEnd += 4;
        size_t dllLength = endPos - dllHeaderEnd - 2;

        authResult.dllBytes.assign(rawData.begin() + dllHeaderEnd, rawData.begin() + dllHeaderEnd + dllLength);
        authResult.success = true;
    } else {
        MessageBoxW(NULL, L"Authentication failed: the executable mod file is corrupted.", L"Critical Error", MB_OK | MB_ICONERROR);
        std::exit(ERROR_INVALID_DATA);
    }

    return authResult;
}

extern void* ManualMapDll(const std::vector<char>& dllBytes);
extern void* GetExportByOrdinal(void* imageBase, WORD ordinal);

static DWORD FindProcess(const std::wstring& processName) {
    DWORD pid = 0;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);

    if (snapshot != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W processEntry;
        processEntry.dwSize = sizeof(processEntry);

        if (Process32FirstW(snapshot, &processEntry)) {
            do {
                if (processName == processEntry.szExeFile) {
                    pid = processEntry.th32ProcessID;
                    break;
                }
            } while (Process32NextW(snapshot, &processEntry));
        }
        CloseHandle(snapshot);
    }

    return pid;
}

void ParseUrl(const std::string& fullUrl, std::wstring& outServer, std::wstring& outPath) {
    std::string url = fullUrl;
    if (url.rfind("https://", 0) == 0) url = url.substr(8);
    size_t slashPos = url.find('/');
    std::string serverStr = (slashPos == std::string::npos) ? url : url.substr(0, slashPos);
    std::string pathStr = (slashPos == std::string::npos) ? "/" : url.substr(slashPos);
    outServer = std::wstring(serverStr.begin(), serverStr.end());
    outPath = std::wstring(pathStr.begin(), pathStr.end());
}

typedef UINT64(WINAPI* ManualMapFn)(HANDLE, const BYTE*, size_t, DWORD, PVOID);

std::vector<char> SendDownloadRequest(const std::string& request_id, const std::string& game_id) {
    std::vector<char> outputData;

    // 1. Determine region base URL
    std::wstring serverHost = IsRussianIP() ? L"api-ru.talok.site" : L"api.talok.site";
    std::wstring requestPath = L"/download";

    // 2. Form JSON request body using cJSON
    cJSON* payload = cJSON_CreateObject();
    if (!payload) {
        MessageBoxW(NULL, L"Failed to allocate memory for JSON payload.", L"Critical Error", MB_OK | MB_ICONERROR);
        std::exit(ERROR_NOT_ENOUGH_MEMORY);
    }

    cJSON_AddStringToObject(payload, "requestId", request_id.c_str());
    cJSON_AddStringToObject(payload, "gameId", game_id.c_str());
    char* jsonStr = cJSON_PrintUnformatted(payload);

    if (!jsonStr) {
        cJSON_Delete(payload);
        MessageBoxW(NULL, L"Failed to serialize JSON request body.", L"Critical Error", MB_OK | MB_ICONERROR);
        std::exit(ERROR_INVALID_DATA);
    }

    std::string jsonBody = jsonStr;
    cJSON_free(jsonStr);
    cJSON_Delete(payload);

    // 3. Initialize WinHTTP session
    HttpHandle hSession(WinHttpOpen(L"TalokLauncher/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    AssertWinHttp(hSession.IsValid());

    BOOL bSetTimeouts = WinHttpSetTimeouts(hSession, 1500, 2000, 1000, 3000);
    AssertWinHttp(bSetTimeouts);

    // 4. Connect to server via HTTPS (Port 443)
    HttpHandle hConnect(WinHttpConnect(hSession, serverHost.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
    AssertWinHttp(hConnect.IsValid());

    // 5. Create POST request
    HttpHandle hRequest(WinHttpOpenRequest(hConnect, L"POST", requestPath.c_str(), 
        NULL, WINHTTP_NO_REFERER, 
        WINHTTP_DEFAULT_ACCEPT_TYPES, 
        WINHTTP_FLAG_SECURE));
    AssertWinHttp(hRequest.IsValid());

    // Enable automatic redirect policy
    DWORD dwOption = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &dwOption, sizeof(dwOption));

    // 6. Add Content-Type header
    LPCWSTR headers = L"Content-Type: application/json\r\n";
    BOOL bAddHeader = WinHttpAddRequestHeaders(hRequest, headers, -1, WINHTTP_ADDREQ_FLAG_ADD);
    AssertWinHttp(bAddHeader);

    // 7. Send request with payload
    BOOL bSend = WinHttpSendRequest(hRequest, 
        WINHTTP_NO_ADDITIONAL_HEADERS, 0, 
        (LPVOID)jsonBody.c_str(), (DWORD)jsonBody.length(), 
        (DWORD)jsonBody.length(), 0);
    AssertWinHttp(bSend);

    // 8. Receive response
    BOOL bResponse = WinHttpReceiveResponse(hRequest, NULL);
    AssertWinHttp(bResponse);

    // Query Content-Length header for buffer pre-allocation
    DWORD dwContentLength = 0;
    DWORD dwSizeOfHeader = sizeof(dwContentLength);
    BOOL bHasLength = WinHttpQueryHeaders(hRequest, 
        WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, 
        WINHTTP_HEADER_NAME_BY_INDEX, 
        &dwContentLength, 
        &dwSizeOfHeader, 
        WINHTTP_NO_HEADER_INDEX);

    if (bHasLength && dwContentLength > 0) {
        outputData.reserve(dwContentLength); // reserve эффективнее resize, так как не заполняет вектор нулями
    }

    // 9. Download chunks directly to the vector
    DWORD dwTotalDownloaded = 0;
    while (true) {
        DWORD dwAvailable = 0;
        BOOL bQueryData = WinHttpQueryDataAvailable(hRequest, &dwAvailable);
        AssertWinHttp(bQueryData);

        if (dwAvailable == 0) break; // Download complete

        size_t currentSize = outputData.size();
        outputData.resize(currentSize + dwAvailable);

        DWORD dwDownloaded = 0;
        BOOL bRead = WinHttpReadData(hRequest, &outputData[currentSize], dwAvailable, &dwDownloaded);
        AssertWinHttp(bRead);

        dwTotalDownloaded += dwDownloaded;
        if (dwDownloaded < dwAvailable) {
            outputData.resize(currentSize + dwDownloaded);
        }
    }

    // Shrink allocation if required to match exact size
    if (outputData.size() != dwTotalDownloaded) {
        outputData.resize(dwTotalDownloaded);
    }

    // All HttpHandles (hRequest, hConnect, hSession) will close gracefully via RAII here
    return outputData; 
}

static void* base_addr;

class WinHandle {
private:
    HANDLE m_handle = NULL;
public:
    WinHandle() = default;
    explicit WinHandle(HANDLE h) : m_handle(h) {}
    ~WinHandle() { Close(); }

    WinHandle(const WinHandle&) = delete;
    WinHandle& operator=(const WinHandle&) = delete;

    WinHandle(WinHandle&& other) noexcept : m_handle(other.m_handle) { other.m_handle = NULL; }
    WinHandle& operator=(WinHandle&& other) noexcept {
        if (this != &other) { Close(); m_handle = other.m_handle; other.m_handle = NULL; }
        return *this;
    }

    void Close() { if (m_handle && m_handle != INVALID_HANDLE_VALUE) { CloseHandle(m_handle); m_handle = NULL; } }
    bool IsValid() const { return m_handle != NULL && m_handle != INVALID_HANDLE_VALUE; }
    operator HANDLE() const { return m_handle; }
};

std::string WStringToString(const std::wstring& wstr) {
    if (wstr.empty()) return "";
    int size_needed = WideCharToMultiByte(CP_UTF8, 0, &wstr[0], (int)wstr.size(), NULL, 0, NULL, NULL);
    std::string strTo(size_needed, 0);
    WideCharToMultiByte(CP_UTF8, 0, &wstr[0], (int)wstr.size(), &strTo[0], size_needed, NULL, NULL);
    return strTo;
}

BYTE g_UserId[16];

void LoadMod(CheatData& data) 
{
    // Макрос для вывода MessageBox и сброса статуса без прерывания процесса
#define SHOW_MOD_ERROR(err_code) \
        { \
            data.State = CheatState::ReadyToLoad; \
            std::wstring msg = L"LINE: " + std::to_wstring(__LINE__) + L" Error " + std::to_wstring(err_code); \
            MessageBoxW(NULL, msg.c_str(), L"Error", MB_OK | MB_ICONERROR); \
        }

    // 1. Поиск процесса игры
    DWORD pid = FindProcess(data.ProcName);
    if (pid == 0)
    {
        data.State = CheatState::NotRunning;
        MessageBoxW(NULL, L"Error: Game process is not running.", L"Error", MB_OK | MB_ICONERROR);
        return;
    }

    // 2. Получение адреса первой функции
    typedef const BYTE* (WINAPI* GetReqIdFn)();
    void* func_address = GetExportByOrdinal(base_addr, 1);
    if (!func_address) {
        SHOW_MOD_ERROR(ERROR_PROC_NOT_FOUND);
        return;
    }

    GetReqIdFn get_req_id_ptr = reinterpret_cast<GetReqIdFn>(func_address);
    const BYTE* ptr = get_req_id_ptr();
    if (!ptr) {
        SHOW_MOD_ERROR(ERROR_INVALID_ADDRESS);
        return;
    }

    // Формируем Request ID
    Hax::StringBuilder<128> sb;
    for (size_t i = 0; i < 40; ++i) {
        sb.AppendF("%02x", (int)ptr[i]);
    }
    std::string request_id_hex = sb.CStr();

    // 3. Скачивание данных
    std::vector<char> full_bytes = SendDownloadRequest(request_id_hex, data.Id);
    if (full_bytes.empty())
    {
        SHOW_MOD_ERROR(ERROR_EMPTY);
        return;
    }

    DWORD size = static_cast<DWORD>(full_bytes.size());

    // 4. Создание Shared Memory через RAII
    WinHandle shmem(CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, size, NULL));
    if (!shmem.IsValid()) {
        SHOW_MOD_ERROR(GetLastError());
        return;
    }

    LPVOID view = MapViewOfFile(shmem, FILE_MAP_WRITE, 0, 0, size);
    if (!view) {
        SHOW_MOD_ERROR(GetLastError());
        return;
    }
    std::memcpy(view, full_bytes.data(), full_bytes.size());
    UnmapViewOfFile(view);

    // 5. Открытие процесса для дублирования хэндла
    WinHandle process_h(OpenProcess(PROCESS_DUP_HANDLE, FALSE, pid));
    if (!process_h.IsValid()) {
        SHOW_MOD_ERROR(GetLastError());
        return;
    }

    HANDLE target_shmem = NULL;
    BOOL dup = DuplicateHandle(
        GetCurrentProcess(),
        shmem,
        process_h,
        &target_shmem,
        0,
        FALSE,
        DUPLICATE_SAME_ACCESS
    );
    if (!dup) {
        SHOW_MOD_ERROR(GetLastError());
        return;
    }

    // 6. Открытие процесса игры для маппинга
    WinHandle game_proc_handle(OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid));
    if (!game_proc_handle.IsValid()) {
        SHOW_MOD_ERROR(GetLastError());
        return;
    }

    // 7. Получение адреса маппера
    void* func_address_1 = GetExportByOrdinal(base_addr, 2); 
    if (!func_address_1) {
        SHOW_MOD_ERROR(ERROR_PROC_NOT_FOUND);
        return;
    }

    ManualMapFn manual_map_ptr = reinterpret_cast<ManualMapFn>(func_address_1);

    // Вызов инъекции
    UINT64 return_val = manual_map_ptr(
        game_proc_handle,
        (const BYTE*)g_Auth.dllBytes.data(),
        g_Auth.dllBytes.size(),
        1,
        target_shmem
    );

    // 8. Анализ результата маппера
    if (return_val != 0) {
        SHOW_MOD_ERROR(return_val);
        return;
    }

    // Успешное завершение — функция отработала, хэндлы закрылись сами, лаунчер работает дальше
#undef SHOW_MOD_ERROR
}

extern bool g_Running;

static void BackgroundThread()
{
    CoInitialize(0);

    for (auto& data : g_Cheats)
    {
        std::string fullUrl(data.IconLink.length(), '\0');
        for (size_t i = 0; i < data.IconLink.length(); ++i) {
            fullUrl[i] = static_cast<char>(data.IconLink[i]);
        }

        std::wstring server, path;
        ParseUrl(fullUrl, server, path);

        auto bytes = DownloadBytes(server, path);
        data.Icon = Hax::Gui::LoadImageFromMemory({(const BYTE*)bytes.data(), bytes.size()});
    }

    CoUninitialize();

    while (g_Running)
    {
        CheatState states[64]{};

        HANDLE hSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (hSnapshot != INVALID_HANDLE_VALUE)
        {
            PROCESSENTRY32W pe;
            pe.dwSize = sizeof(PROCESSENTRY32W);

            if (Process32FirstW(hSnapshot, &pe)) {
                do {
                    std::wstring wProcName(pe.szExeFile);

                    for (size_t i = 0; i < g_Cheats.size(); ++i)
                    {
                        if (g_Cheats[i].ProcName == wProcName)
                        {
                            states[i] = CheatState::ReadyToLoad;
                        }
                    }
                } while (Process32NextW(hSnapshot, &pe));
            }
            CloseHandle(hSnapshot);
        }

        for (size_t i = 0; i < g_Cheats.size(); ++i)
        {
            std::wstring eventName = L"Local\\" + std::wstring(g_Cheats[i].Id.begin(),g_Cheats[i].Id.end()) + L"_Disable";
            HANDLE hEvent = OpenEventW(SYNCHRONIZE, FALSE, eventName.c_str());
            if (hEvent != NULL)
            {
                g_Cheats[i].State = CheatState::Loaded;
                CloseHandle(hEvent);
            }
        }

        for (size_t i = 0; i < g_Cheats.size(); ++i)
        {
            auto& data = g_Cheats[i];
            //data.WannaLoad &= states[i] == CheatState::ReadyToLoad;

            //if (data.WannaLoad)
            //{
            //    data.WannaLoad = false;
            //    states[i] = CheatState::Loading;

            //    //...
            //}

            data.State = (states[i] == CheatState::NotRunning) ? CheatState::NotRunning : (CheatState)Hax::Max((int)data.State, (int)states[i]);
        }

        std::this_thread::sleep_for(std::chrono::seconds(2));
    }
}

static Hax::IniFile g_Ini;

static BOOL GetLocalLowGamePath(WCHAR* outBuffer, DWORD bufferSize) 
{
    PWSTR pszAppDataPath = NULL;
    HRESULT hr = SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, NULL, &pszAppDataPath);
    if (FAILED(hr)) return FALSE;

    BOOL bSuccess = FALSE;

    PathRemoveFileSpecW(pszAppDataPath);
    PathCombineW(outBuffer, pszAppDataPath, L"LocalLow");
    CoTaskMemFree(pszAppDataPath);
    return bSuccess;
}

static void GetConfigPath(WCHAR path[])
{
    GetLocalLowGamePath(path, MAX_PATH);
    PathAppendW(path, L"Talok");
    CreateDirectoryW(path, 0);
    PathAppendW(path, L"Launcher");
    CreateDirectoryW(path, 0);
    PathAppendW(path, L"config.ini");
}

static void HandleErrorFromModule(DWORD err, const wchar_t* lib)
{
    if (err != ERROR_SUCCESS)
    {
        wchar_t buf[255]{};
        FormatMessageW(
            FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_IGNORE_INSERTS,
            GetModuleHandle(lib),
            err,
            MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
            buf,
            ARRAYSIZE(buf),
            nullptr
        );

        MessageBoxW(NULL, buf, L"Critical error", MB_OK | MB_ICONERROR);
        std::exit(static_cast<int>(err)); // Чистый выход
    }
}

static void GetLogPath(WCHAR path[])
{
    GetLocalLowGamePath(path, MAX_PATH);
    PathAppendW(path, L"Talok");
    CreateDirectoryW(path, 0);
    PathAppendW(path, L"Launcher");
    CreateDirectoryW(path, 0);
    PathAppendW(path, L"logs.txt");
}

static bool UseConsole;

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow)
{
    LANGID langId = ::GetUserDefaultUILanguage();
    WORD primaryLang = PRIMARYLANGID(langId);
    switch (primaryLang)
    {
        case LANG_RUSSIAN:  g_Lang = Lang::Lang_Ru; break;
        case LANG_CHINESE:  g_Lang = Lang::Lang_Ch; break;
        default:            g_Lang = Lang::Lang_Eng; break;
    }

    WCHAR path[MAX_PATH]{};
    GetConfigPath(path);
    Hax::IniCreate(g_Ini, path);
    Hax::IniAddEntry(g_Ini, "Settings", "Lang", &g_Lang, Hax::IniFileWrite_Int, Hax::IniFileRead_Int);
    Hax::IniAddEntry(g_Ini, "Settings", "Console", &UseConsole, Hax::IniFileWrite_Bool, Hax::IniFileRead_Bool);
    Hax::IniLoad(g_Ini);

    WCHAR path2[MAX_PATH]{};
    GetLogPath(path2);
    Hax::InitLogFile(g_Logger, path2, UseConsole);

    wchar_t szPath[MAX_PATH];
    GetModuleFileNameW(NULL, szPath, MAX_PATH);
    std::wstring currentExePath = szPath;

    wchar_t szDir[MAX_PATH];
    wcscpy_s(szDir, currentExePath.c_str());
    PathRemoveFileSpecW(szDir);
    std::wstring currentDir = szDir;

    std::wstring oldExePath = currentDir + L"\\old_talok.exe";

    HRESULT hrCom = CoInitialize(NULL);

    auto json_raw = PerformanceHttpsGet(L"github.com", L"/TalokOrg/assets/releases/download/1.0/updater.json");

    cJSON* data = cJSON_Parse(json_raw.c_str());
    if (data)
    {
        cJSON* json_version = cJSON_GetObjectItemCaseSensitive(data, "version");
        cJSON* json_url = cJSON_GetObjectItemCaseSensitive(data, "url");
        cJSON* json_sha256 = cJSON_GetObjectItemCaseSensitive(data, "sha256");

        int version = (json_version && cJSON_IsNumber(json_version)) ? json_version->valueint : 0;
        std::string url = (json_url && cJSON_IsString(json_url) && json_url->valuestring) ? json_url->valuestring : "";
        std::string sha256 = (json_sha256 && cJSON_IsString(json_sha256) && json_sha256->valuestring) ? json_sha256->valuestring : "";
        //printf("version %d\n, url %s\n, sha256 %s\n", version, url.c_str(), sha256.c_str());
        if (version > VERSION)
        {
            std::wstring newExePath = currentDir + L"\\talok.exe";
            MoveFileExW(currentExePath.c_str(), oldExePath.c_str(), MOVEFILE_REPLACE_EXISTING);
            IProgressDialog* pProgressDlg = nullptr;
            HRESULT hr = CoCreateInstance(CLSID_ProgressDialog, NULL, CLSCTX_INPROC_SERVER, IID_IProgressDialog, (void**)&pProgressDlg);
            if (SUCCEEDED(hr)) {
                pProgressDlg->SetTitle(L"Updating Talok Launcher");
                pProgressDlg->SetLine(1, L"Downloading file...", FALSE, NULL);
                pProgressDlg->StartProgressDialog(NULL, NULL, PROGDLG_NOTIME | PROGDLG_AUTOTIME | PROGDLG_NOMINIMIZE, NULL);
            }
            //puts("Скачивание новой версии...");
            auto exeBytes = DownloadBytes(L"github.com", L"/TalokOrg/assets/releases/download/1.0/talok.exe", pProgressDlg);

            if (pProgressDlg) {
                pProgressDlg->StopProgressDialog();
                pProgressDlg->Release();
            }
            FILE* f;
            _wfopen_s(&f, newExePath.c_str(), L"wb");
            if (!f) {
                //fputs("Не удалось создать файл на запись.\n", stderr);
                MoveFileExW(oldExePath.c_str(), currentExePath.c_str(), MOVEFILE_REPLACE_EXISTING);
                cJSON_Delete(data);
                return 1;
            }
            fwrite(exeBytes.data(), 1, exeBytes.size(), f);
            fclose(f);
            //puts("Запуск новой версии...");
            STARTUPINFOW si = { sizeof(si) };
            PROCESS_INFORMATION pi = { 0 };
            BOOL success = CreateProcessW(
                newExePath.c_str(),
                NULL, NULL, NULL, FALSE, 
                CREATE_NEW_CONSOLE,
                NULL, NULL, &si, &pi
            );
            if (success) {
                CloseHandle(pi.hProcess);
                CloseHandle(pi.hThread);
                //puts("Обновление завершено успешно. Закрытие старого процесса...");
                cJSON_Delete(data);
                ExitProcess(0);
            } else {
                //fprintf(stderr, "Не удалось запустить новый процесс. Код ошибки: %lu\n", GetLastError());
                MoveFileExW(oldExePath.c_str(), currentExePath.c_str(), MOVEFILE_REPLACE_EXISTING);
            }
        }
        else
        {
            //printf("Version ok\n");
        }
        cJSON_Delete(data);
    }

    HANDLE hMutex = CreateMutexW(NULL, FALSE, L"Local\\TalokLauncherMutex");
    if (hMutex == NULL) {
        return 1; // Ошибка создания системного объекта
    }

    DWORD waitResult = WaitForSingleObject(hMutex, 3000);
    if (waitResult == WAIT_OBJECT_0 || waitResult == WAIT_ABANDONED) {
        wchar_t szPath[MAX_PATH];
        GetModuleFileNameW(NULL, szPath, MAX_PATH);

        PathRemoveFileSpecW(szPath);
        std::wstring oldExePath = std::wstring(szPath) + L"\\old_talok.exe";

        DWORD attributes = GetFileAttributesW(oldExePath.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
            DeleteFileW(oldExePath.c_str());
        }
    } 
    else if (waitResult == WAIT_TIMEOUT) {
        CloseHandle(hMutex);
        return 0; 
    }

    std::wstring authServer = L"api.talok.site";
    if (IsRussianIP()) {
        //puts("Определен RU регион. Подключение к СНГ серверу...");
        authServer = L"api-ru.talok.site";
    } else {
        //puts("Определен глобальный регион. Подключение к Global серверу...");
    }

    // 2. Делаем запрос авторизации
    //puts("Авторизация и получение игровых метаданных...");
    g_Auth = PerformAuth(authServer);

    if (!g_Auth.success) {
        //fputs("Ошибка авторизации или парсинга Multipart данных!\n", stderr);
        return 1;
    }

    // 3. Обрабатываем полученную Первую часть (JSON)
    cJSON* root = cJSON_Parse(g_Auth.gamesJson.c_str());
    if (root) 
    {
        //puts("\n=== Список доступных игр ===");

        cJSON* games = cJSON_GetObjectItemCaseSensitive(root, "games");
        if (cJSON_IsArray(games)) {
            int games_size = cJSON_GetArraySize(games);
            g_Cheats.resize(games_size);

            for (int i = 0; i < games_size; ++i) {
                cJSON* game = cJSON_GetArrayItem(games, i);
                if (!game) continue;

                cJSON* json_id = cJSON_GetObjectItemCaseSensitive(game, "id");
                cJSON* json_name = cJSON_GetObjectItemCaseSensitive(game, "name");
                cJSON* json_version = cJSON_GetObjectItemCaseSensitive(game, "version");
                cJSON* json_updated = cJSON_GetObjectItemCaseSensitive(game, "updated");
                cJSON* json_icon = cJSON_GetObjectItemCaseSensitive(game, "icon");
                cJSON* json_proc = cJSON_GetObjectItemCaseSensitive(game, "process_name");
                cJSON* json_tags = cJSON_GetObjectItemCaseSensitive(game, "tags");

                std::string id_str = (json_id && cJSON_IsString(json_id) && json_id->valuestring) ? json_id->valuestring : "";
                std::string name_str = (json_name && cJSON_IsString(json_name) && json_name->valuestring) ? json_name->valuestring : "";
                std::string version_str = (json_version && cJSON_IsString(json_version) && json_version->valuestring) ? json_version->valuestring : "";
                std::string updated_str = (json_updated && cJSON_IsString(json_updated) && json_updated->valuestring) ? json_updated->valuestring : "";
                std::string url = (json_icon && cJSON_IsString(json_icon) && json_icon->valuestring) ? json_icon->valuestring : "";
                std::string proc_name = (json_proc && cJSON_IsString(json_proc) && json_proc->valuestring) ? json_proc->valuestring : "";
                std::string tags = (json_tags && cJSON_IsString(json_tags) && json_tags->valuestring) ? json_tags->valuestring : "";
                g_Cheats[i] = CheatData
                {
                    (size_t)-1,
                    id_str,
                    std::wstring(name_str.begin(), name_str.end()),
                    std::wstring(proc_name.begin(), proc_name.end()),
                    std::wstring(version_str.begin(), version_str.end()),
                    std::wstring(updated_str.begin(), updated_str.end()),
                    std::wstring(url.begin(), url.end()),
                    std::wstring(tags.begin(), tags.end()),
                    CheatState::NotRunning,
                };
                //printf("- [%s] %s (Процесс: %s, Версия: %s, Иконка: %s)\n",
                    //id_str.c_str(), name_str.c_str(), proc_name.c_str(), version_str.c_str(), url.c_str());
            }
        }
        cJSON_Delete(root);
    }

   // printf("\nУспешно получены байты DLL. Размер: %zu байт.\n", g_Auth.dllBytes.size());

    base_addr = ManualMapDll(g_Auth.dllBytes);
    //printf("Базовый адрес client.dll: %p\n", base_addr);

    void* func1 = GetExportByOrdinal(base_addr, 1);
    //printf("Func1: %p\n", func1);

    void* func2 = GetExportByOrdinal(base_addr, 2);
    //printf("Func2: %p\n", func2);

    auto func3 = (void(*)(BYTE*))GetExportByOrdinal(base_addr, 3);
    func3(g_UserId);
    
    /*g_Cheats.emplace_back(-1, "game", L"R.E.P.O.", L"repo.exe", L"1.3.2b", L"2026.08.03", CheatState::NotRunning, L"url", false);
    g_Cheats.emplace_back(-1, "game", L"PEAK", L"repo.exe", L"1.3.2b", L"2026.08.03", CheatState::ReadyToLoad, L"url", false);
    g_Cheats.emplace_back(-1, "game", L"PEAK", L"repo.exe", L"1.3.2b", L"2026.08.03", CheatState::Loading, L"url", false);
    g_Cheats.emplace_back(-1, "game", L"PEAK", L"repo.exe", L"1.3.2b", L"2026.08.03", CheatState::Loaded, L"url", false);*/

    SetupWindow();

    std::thread monitorThread(BackgroundThread);

    RenderWindow();
    CoUninitialize();

    if (monitorThread.joinable())
        monitorThread.join();

    Hax::IniSave(g_Ini);

    return 0;
}