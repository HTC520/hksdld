#include <windows.h>
#include <wininet.h>
#include <cstdio>
#pragma comment(lib, "wininet.lib")

int main() {
    HINTERNET s = InternetOpenA("diag/1.0", INTERNET_OPEN_TYPE_DIRECT, nullptr, nullptr, 0);
    printf("open=%p err=%lu\n", s, GetLastError());
    HINTERNET c = InternetConnectA(s, "127.0.0.1", 54051, nullptr, nullptr, INTERNET_SERVICE_HTTP, 0, 0);
    printf("connect=%p err=%lu\n", c, GetLastError());
    HINTERNET r = HttpOpenRequestA(c, "GET", "/lol-gameflow/v1/gameflow-phase", nullptr, nullptr,
        nullptr, INTERNET_FLAG_SECURE | INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE |
        INTERNET_FLAG_IGNORE_CERT_CN_INVALID | INTERNET_FLAG_IGNORE_CERT_DATE_INVALID, 0);
    printf("openReq=%p err=%lu\n", r, GetLastError());
    DWORD flags = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID |
                  SECURITY_FLAG_IGNORE_CERT_DATE_INVALID | SECURITY_FLAG_IGNORE_WRONG_USAGE;
    printf("setFlags=%lu err=%lu\n", InternetSetOptionA(r, INTERNET_OPTION_SECURITY_FLAGS, &flags, sizeof(flags)), GetLastError());
    BOOL ok = HttpSendRequestA(r, "Authorization: Basic cmlvdDpielh4UEdnQ1pCRzN1VWtCRUlOVFZYaw==", -1, nullptr, 0);
    printf("send=%lu err=%lu\n", ok, GetLastError());
    DWORD st = 0, sz = sizeof(st);
    HttpQueryInfoA(r, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &st, &sz, nullptr);
    printf("status=%lu\n", st);
    char buf[512]; DWORD got = 0;
    if (InternetReadFile(r, buf, sizeof(buf) - 1, &got)) {
        buf[got] = 0;
        printf("body=%s\n", buf);
    }
    InternetCloseHandle(r); InternetCloseHandle(c); InternetCloseHandle(s);
    return 0;
}
