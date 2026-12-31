// The signed update list first, GitHub second (updatelist.h), for the updater of the stub, which is C.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <stdlib.h>
#include <string.h>
#include "hlmod_common.h"
#ifndef HLMOD_DEV_HOOKS   // a release has no test variables: updatelist.h then finds none of them set
static DWORD NoVariable(LPCWSTR, LPWSTR, DWORD) { return 0; }
#define GetEnvironmentVariableW NoVariable
#endif
#include "updatelist.h"
#include "updater.h"

static const int kFeedBudgetMs = 5000;   // one question for the list or to GitHub's API, with the whole answer

// A server that let us wait for nothing is not asked again in this start: each question to it costs about 4 s.
static updatelist::GetFn Getter(int budgetMs, bool json) {
    return [budgetMs, json](const std::wstring& url, size_t maxBytes, std::string& body) {
        static std::vector<std::wstring> silent;
        size_t b = url.find(L"://"), e = b == std::wstring::npos ? b : url.find(L'/', b + 3);
        const std::wstring server = url.substr(0, e);
        if (updatelist::Blocked(server)) { hl_log("updates: %s is blocked by the test", hl_u8(server.c_str())); return false; }
        for (auto& s : silent) if (s == server) { hl_log("updates: %s gave no answer just now, not asked again", hl_u8(server.c_str())); return false; }
        unsigned char* p = nullptr; size_t n = 0; const DWORD t0 = GetTickCount();
        const int status = hl_http_get(hl_u8(url.c_str()), budgetMs, json, maxBytes, &p, &n);
        if (status == 200) body.assign((const char*)p, n);
        else if (!status && GetTickCount() - t0 > 2500) silent.push_back(server);
        free(p); return status == 200;
    };
}

int hl_update_feed(const wchar_t* cache, const char* api, char** json) {
    std::string body;
    if (!updatelist::Feed(cache, false, "", Getter(kFeedBudgetMs, false), hl_log,
                          [&](std::string& b) { return Getter(kFeedBudgetMs, true)(updatelist::Wide(api), 1 << 20, b); }, body)) return 0;
    *json = _strdup(body.c_str());
    return *json != nullptr;
}

int hl_update_file(const char* url, int budget_ms, size_t maxlen, unsigned char** out, size_t* outlen) {
    std::string body;
    *out = nullptr; *outlen = 0;
    if (!updatelist::Get(updatelist::Wide(url), maxlen, Getter(budget_ms, false), hl_log, body)) return 0;
    *out = (unsigned char*)malloc(body.size() + 1);
    if (!*out) return 0;
    memcpy(*out, body.c_str(), body.size() + 1);
    *outlen = body.size();
    return 1;
}

int hl_update_knows(const char* url) { return updatelist::Knows(updatelist::Wide(url)); }
