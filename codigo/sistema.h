/* LinVoice - instalacao, atalhos e atualizacao (incluido por main.c) */
#include <winhttp.h>
#include <bcrypt.h>
#define VERSAO L"1.6.0"
#ifndef BASE_HOST
#define BASE_HOST L"raw.githubusercontent.com"
#define BASE_PATH L"/linharty/linharty-voz/main/"
#define BASE_PORT 443
#define BASE_FLAG WINHTTP_FLAG_SECURE
#endif
enum { U_NADA, U_PROCURA, U_IGUAL, U_NOVA, U_BAIXA, U_ERRO, U_SEMREDE };
static volatile LONG upd, upd_pct, upd_manual; static WCHAR upd_v[32], upd_notas[160]; static char upd_sha[65]; static DWORD upd_tam;

/* baixa um arquivo do endereco fixo; devolve memoria (free) */
static BYTE *baixa(const WCHAR *nome, DWORD *tam, DWORD max, BOOL pct) {
    BYTE *r = NULL; DWORD n = 0, cap = 0; BOOL ok = FALSE; WCHAR path[300];
    HINTERNET s = WinHttpOpen(L"LinhartyVoz/" VERSAO, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0), c = NULL, q = NULL;
    if (!s) return NULL;
    WinHttpSetTimeouts(s, 10000, 10000, 15000, 30000);
    _snwprintf(path, 300, BASE_PATH L"%ls?t=%lu", nome, (unsigned long)(GetTickCount64() / 1000));
    if ((c = WinHttpConnect(s, BASE_HOST, BASE_PORT, 0)) && (q = WinHttpOpenRequest(c, L"GET", path, NULL, NULL, NULL, BASE_FLAG)) &&
        WinHttpSendRequest(q, NULL, 0, NULL, 0, 0, 0) && WinHttpReceiveResponse(q, NULL)) {
        DWORD st = 0, l = sizeof st; WinHttpQueryHeaders(q, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &st, &l, NULL);
        if (st == 200) for (;;) {
            DWORD got = 0; if (n + 65536 > cap) { cap = cap ? cap * 2 : 262144; BYTE *t = realloc(r, cap); if (!t) break; r = t; }
            if (!WinHttpReadData(q, r + n, 65536, &got)) break;
            if (!got) { ok = TRUE; break; }
            n += got; if (n > max) break;
            if (pct && upd_tam) upd_pct = (LONG)(100.0 * n / upd_tam);
        }
    }
    if (q) WinHttpCloseHandle(q);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s); if (!ok) { free(r); return NULL; } *tam = n; return r;
}
static BOOL campo(const char *j, const char *k, char *o, int max) {
    char key[32]; snprintf(key, 32, "\"%s\"", k); const char *p = strstr(j, key); if (!p) return FALSE;
    p += strlen(key); while (*p == ' ' || *p == ':') p++; 
    BOOL q = *p == '"'; if (q) p++;
    int n = 0; while (*p && (q ? *p != '"' : (*p >= '0' && *p <= '9')) && n < max - 1) o[n++] = *p++;
    o[n] = 0; return n > 0;
}
static int maior(const WCHAR *a, const WCHAR *b) { int x[3] = {0}, y[3] = {0}; swscanf(a, L"%d.%d.%d", x, x+1, x+2); swscanf(b, L"%d.%d.%d", y, y+1, y+2); for (int i = 0; i < 3; i++) if (x[i] != y[i]) return x[i] > y[i]; return 0; }
static DWORD WINAPI procura_th(void *p) {
    (void)p; DWORD n = 0; char *t = (char*)baixa(L"versao.json", &n, 65536, FALSE), v[32], tam[16], notas[300] = "";
    if (!t) { upd = U_SEMREDE; return 0; }
    if (n > 65535) n = 65535;
    char *j = malloc(n + 1); memcpy(j, t, n); j[n] = 0; free(t);
    if (!campo(j, "v", v, 32) || !campo(j, "sha256", upd_sha, 65) || strlen(upd_sha) != 64 || !campo(j, "tam", tam, 16)) { free(j); upd = U_ERRO; return 0; }
    campo(j, "notas", notas, 300); free(j); upd_tam = (DWORD)atoi(tam);
    MultiByteToWideChar(CP_UTF8, 0, v, -1, upd_v, 32); MultiByteToWideChar(CP_UTF8, 0, notas, -1, upd_notas, 159);
    upd = maior(upd_v, VERSAO) ? U_NOVA : U_IGUAL; return 0;
}
static void procura(BOOL manual) { if (upd == U_PROCURA || upd == U_BAIXA || (upd == U_NOVA && !manual)) return; upd_manual = manual; upd = U_PROCURA; HANDLE h = CreateThread(0, 0, procura_th, 0, 0, 0); if (h) CloseHandle(h); else upd = U_ERRO; }
static void novo_path(WCHAR *o) { GetTempPathW(MAX_PATH - 30, o); wcscat(o, L"LinhartyVoz-atualizacao.exe"); }
static DWORD WINAPI baixa_th(void *p) {
    (void)p; DWORD n = 0; BYTE *b = baixa(L"LinhartyVoz.exe", &n, 200u << 20, TRUE), d[32]; char hx[65]; WCHAR f[MAX_PATH];
    if (!b) { upd = U_ERRO; return 0; }
    BCRYPT_ALG_HANDLE a = NULL; BCRYPT_HASH_HANDLE h = NULL; BOOL ok = FALSE;
    if (n == upd_tam && !BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, NULL, 0) && !BCryptCreateHash(a, &h, NULL, 0, NULL, 0, 0) && !BCryptHashData(h, b, n, 0) && !BCryptFinishHash(h, d, 32, 0)) {
        for (int i = 0; i < 32; i++) sprintf(hx + 2*i, "%02x", d[i]);
        ok = !_stricmp(hx, upd_sha);
    }
    if (h) BCryptDestroyHash(h);
    if (a) BCryptCloseAlgorithmProvider(a, 0);
    if (ok) { novo_path(f); FILE *o = _wfopen(f, L"wb"); ok = o && fwrite(b, 1, n, o) == n; if (o) fclose(o); }
    free(b);
    if (ok) { STARTUPINFOW si = {sizeof si}; PROCESS_INFORMATION pi; WCHAR cmd[MAX_PATH + 8]; _snwprintf(cmd, MAX_PATH + 8, L"\"%ls\"", f);
        ok = CreateProcessW(f, cmd, 0, 0, FALSE, 0, 0, 0, &si, &pi); if (ok) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); } }
    upd = ok ? U_NADA : U_ERRO; return 0;   /* o novo fecha este e se instala */
}
static void atualiza(void) { if (upd != U_NOVA) return; upd_pct = 0; upd = U_BAIXA; HANDLE h = CreateThread(0, 0, baixa_th, 0, 0, 0); if (h) CloseHandle(h); else upd = U_ERRO; }

/* ---- instalacao: o programa mora em %LOCALAPPDATA%\LinhartyVoz */
static void casa(WCHAR *d) { SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, d); wcscat(d, L"\\LinhartyVoz"); }
static BOOL atalho_antigo(int csidl) { WCHAR l[MAX_PATH]; if (FAILED(SHGetFolderPathW(NULL, csidl, NULL, 0, l))) return FALSE; wcscat(l, L"\\Linharty Voz.lnk"); return DeleteFileW(l); }   /* nome usado ate a 1.4 */
static void atalho(int csidl, const WCHAR *exe, BOOL cria) {
    WCHAR l[MAX_PATH]; if (FAILED(SHGetFolderPathW(NULL, csidl, NULL, 0, l))) return;
    wcscat(l, L"\\LinVoice.lnk"); if (!cria) { DeleteFileW(l); return; }
    IShellLinkW *s = NULL; IPersistFile *f = NULL;
    if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void**)&s))) return;
    IShellLinkW_SetPath(s, exe); IShellLinkW_SetDescription(s, L"Melhora a voz do microfone");
    if (SUCCEEDED(IShellLinkW_QueryInterface(s, &IID_IPersistFile, (void**)&f))) { IPersistFile_Save(f, l, TRUE); IPersistFile_Release(f); }
    IShellLinkW_Release(s);
}
static void fecha_antigo(void) {
    for (int t = 0; t < 10; t++) {
        HWND o = FindWindowW(L"LinhartyVoz", NULL); if (!o) return;
        DWORD id = 0; GetWindowThreadProcessId(o, &id); PostMessageW(o, WM_APP + 3, 0, 0);
        HANDLE h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, id);
        if (h) { if (WaitForSingleObject(h, 4000)) { TerminateProcess(h, 0); WaitForSingleObject(h, 2000); } CloseHandle(h); } else Sleep(500);
    }
}
#define UNKEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\LinhartyVoz"
static BOOL mesmo_arquivo(const WCHAR *a, const WCHAR *b) {
    BY_HANDLE_FILE_INFORMATION x, y; BOOL ok = FALSE; HANDLE h = CreateFileW(a, 0, 7, 0, OPEN_EXISTING, 0, 0), k = CreateFileW(b, 0, 7, 0, OPEN_EXISTING, 0, 0);
    if (h != INVALID_HANDLE_VALUE && k != INVALID_HANDLE_VALUE && GetFileInformationByHandle(h, &x) && GetFileInformationByHandle(k, &y))
        ok = x.dwVolumeSerialNumber == y.dwVolumeSerialNumber && x.nFileIndexHigh == y.nFileIndexHigh && x.nFileIndexLow == y.nFileIndexLow;
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    if (k != INVALID_HANDLE_VALUE) CloseHandle(k);
    return ok;
}
static BOOL igual(const WCHAR *a, const WCHAR *b) {
    BOOL r = FALSE; FILE *x = _wfopen(a, L"rb"), *y = _wfopen(b, L"rb"); static char p[65536], q[65536];
    if (x && y) for (;;) { size_t n = fread(p, 1, sizeof p, x), m = fread(q, 1, sizeof q, y); if (n != m || memcmp(p, q, n)) break; if (!n) { r = TRUE; break; } }
    if (x) fclose(x);
    if (y) fclose(y);
    return r;
}
static BOOL instala(const WCHAR *args) {   /* TRUE = ja esta instalado, siga */
    WCHAR me[MAX_PATH], d[MAX_PATH], exe[MAX_PATH], c[MAX_PATH + 64]; GetModuleFileNameW(NULL, me, MAX_PATH); casa(d); _snwprintf(exe, MAX_PATH, L"%ls\\LinhartyVoz.exe", d);
    if (!_wcsicmp(me, exe) || mesmo_arquivo(me, exe)) { WCHAR n[MAX_PATH]; novo_path(n); DeleteFileW(n); return TRUE; }
    BOOL nova = GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES, ok = !nova && igual(me, exe);   /* clicou duas vezes no arquivo baixado: so abre */
    if (!ok) { fecha_antigo(); CreateDirectoryW(d, NULL); for (int i = 0; i < 40 && !(ok = CopyFileW(me, exe, FALSE)) && !(ok = igual(me, exe)); i++) { Sleep(250); fecha_antigo(); } }
    if (!ok) { MessageBoxW(0, L"Não consegui atualizar o LinVoice. Feche o programa na bandeja e tente de novo.", L"LinVoice", MB_ICONWARNING); return FALSE; }
    BOOL tinha = atalho_antigo(CSIDL_DESKTOPDIRECTORY); atalho_antigo(CSIDL_PROGRAMS); atalho(CSIDL_PROGRAMS, exe, TRUE); if (nova || tinha) atalho(CSIDL_DESKTOPDIRECTORY, exe, TRUE);
    HKEY k; if (!RegCreateKeyExW(HKEY_CURRENT_USER, UNKEY, 0, 0, 0, KEY_WRITE, 0, &k, 0)) {
        _snwprintf(c, MAX_PATH + 64, L"\"%ls\" --remover", exe);
#define RS(n, v) RegSetValueExW(k, n, 0, REG_SZ, (const BYTE*)(v), (DWORD)(wcslen(v) + 1) * 2)
        RS(L"DisplayName", L"LinVoice"); RS(L"DisplayVersion", VERSAO); RS(L"Publisher", L"Linharty"); RS(L"DisplayIcon", exe); RS(L"UninstallString", c);
        DWORD one = 1; RegSetValueExW(k, L"NoModify", 0, REG_DWORD, (BYTE*)&one, 4); RegSetValueExW(k, L"NoRepair", 0, REG_DWORD, (BYTE*)&one, 4); RegCloseKey(k); }
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ | KEY_WRITE, &k)) {
        if (!RegQueryValueExW(k, L"LinhartyVoz", 0, 0, 0, 0)) { _snwprintf(c, MAX_PATH + 64, L"\"%ls\" --bandeja", exe); RS(L"LinhartyVoz", c); } RegCloseKey(k); }
    STARTUPINFOW si = {sizeof si}; PROCESS_INFORMATION pi; _snwprintf(c, MAX_PATH + 64, L"\"%ls\" %ls", exe, args);
    if (CreateProcessW(exe, c, 0, 0, FALSE, 0, 0, d, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    return FALSE;
}
static void remove_tudo(void) {
    if (MessageBoxW(0, L"Remover o LinVoice deste computador?\n\nIsso apaga também as regulagens, as gravações de teste e os plugins que estão na pasta dele. O VB-CABLE continua instalado.", L"LinVoice", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    fecha_antigo(); atalho(CSIDL_PROGRAMS, 0, FALSE); atalho(CSIDL_DESKTOPDIRECTORY, 0, FALSE); RegDeleteKeyW(HKEY_CURRENT_USER, UNKEY);
    HKEY k; if (!RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_WRITE, &k)) { RegDeleteValueW(k, L"LinhartyVoz"); RegCloseKey(k); }
    MessageBoxW(0, L"LinVoice removido.", L"LinVoice", MB_OK);   /* antes de apagar: aberto, o .exe ficaria preso */
    WCHAR tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp); WCHAR d[MAX_PATH], cf[MAX_PATH], c[MAX_PATH*3]; casa(d); SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, cf); wcscat(cf, L"\\LinhartyVoz");
    _snwprintf(c, MAX_PATH*3, L"cmd.exe /c ping -n 3 127.0.0.1 >nul & rd /s /q \"%ls\" \"%ls\"", d, cf);
    STARTUPINFOW si = {sizeof si}; PROCESS_INFORMATION pi; if (CreateProcessW(NULL, c, 0, 0, FALSE, CREATE_NO_WINDOW, 0, tmp, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
}
static const void *recurso(int id, DWORD *n) { HRSRC r = FindResourceW(0, MAKEINTRESOURCEW(id), (LPCWSTR)RT_RCDATA); if (!r) return NULL; *n = SizeofResource(0, r); return LockResource(LoadResource(0, r)); }
static Nn *carrega_rede(void) {
    DWORD m = 0; const void *w = recurso(4, &m); WCHAR p[MAX_PATH]; casa(p); wcscat(p, L"\\onnxruntime-1.17.3.dll"); DeleteFileW(p);   /* usada ate a 1.5 */
    return w ? nn_create(w, m) : NULL;
}
