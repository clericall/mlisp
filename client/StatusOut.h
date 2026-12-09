// Reports one line of startup status back to the launcher.
//
// Without this the launcher can only say "starting overlay" and then watch the
// process vanish: the client prints its reasons to stdout/stderr, which a GUI
// launcher never sees. The launcher passes MLESP_STATUS_FILE and logs whatever
// lands here, so a failed start explains itself instead of silently doing
// nothing.
#include <windows.h>

#include <cstdio>
#include <cstdarg>
#include <string>

namespace status {

static std::string Path() {
    char buf[MAX_PATH] = {0};
    DWORD n = GetEnvironmentVariableA("MLESP_STATUS_FILE", buf, sizeof buf);
    if (n == 0 || n >= sizeof buf) return "";
    return std::string(buf, n);
}

void Line(const char* fmt, ...) {
    std::string path = Path();
    if (path.empty()) return;

    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);

    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "a") != 0 || !f) return;
    fputs(msg, f);
    fputc('\n', f);
    fclose(f);
}

}  // namespace status