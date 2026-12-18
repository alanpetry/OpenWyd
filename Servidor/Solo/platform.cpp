#include <Windows.h>
#include <emscripten.h>
#include <fcntl.h>
#include <string>

// TMSrv's desktop console and its title bar are absent in the browser.
DWORD timeGetTime() { return static_cast<DWORD>(emscripten_get_now()); }
DWORD GetTickCount() { return timeGetTime(); }
HDC GetDC(HWND) { return nullptr; }
int ReleaseDC(HWND, HDC) { return 1; }
HGDIOBJ SelectObject(HDC, HGDIOBJ object) { return object; }
DWORD SetTextColor(HDC, DWORD color) { return color; }
BOOL SetWindowText(HWND, LPCSTR) { return TRUE; }
BOOL SetWindowTextA(HWND, LPCSTR) { return TRUE; }
BOOL TextOutA(HDC, int, int, LPCSTR, int) { return TRUE; }
int MessageBox(HWND, LPCSTR text, LPCSTR title, UINT) {
    fprintf(stderr, "[TMSrv] %s %s\n", title ? title : "", text ? text : "");
    return 0;
}
int MessageBoxA(HWND h, LPCSTR text, LPCSTR title, UINT type) {
    return MessageBox(h, text, title, type);
}
int openwyd_open_compat(const char *path, int flags, int mode) {
    std::string name(path);
    for (char &c : name)
        if (c == '\\')
            c = '/';
    // Match the Windows filenames used by the NPC and summon tables.
    while (!name.empty() && name.back() == '.')
        name.pop_back();
    if (name == "./BaseSummon/Dragao_menor")
        name = "./BaseSummon/Dragao_Menor";
    return open(name.c_str(), flags, mode);
}
