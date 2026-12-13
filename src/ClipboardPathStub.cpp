#if !defined(__APPLE__)
// Non-macOS clipboard file-path lookup (see ClipboardPath.mm for macOS).
// Windows: CF_HDROP file list from the clipboard, loaded dynamically from
// user32/shell32 so no extra link flags are needed. Linux: asks xclip
// (X11) or wl-paste (Wayland) for the clipboard text/URI list when present.
// Returns an empty string when no file path is available.
#include "ClipboardPath.hpp"
#include <cstdio>
#include <string>

#if defined(_WIN32)
#include <windows.h>

typedef BOOL(WINAPI* PFN_OpenClipboard)(HWND);
typedef BOOL(WINAPI* PFN_CloseClipboard)(void);
typedef HANDLE(WINAPI* PFN_GetClipboardData)(UINT);
typedef UINT(WINAPI* PFN_DragQueryFileA)(HDROP, UINT, LPSTR, UINT);

std::string getClipboardFilePath() {
	HMODULE user32 = LoadLibraryA("user32.dll");
	HMODULE shell32 = LoadLibraryA("shell32.dll");
	if (!user32 || !shell32) return std::string();
	PFN_OpenClipboard openClipboard = (PFN_OpenClipboard) GetProcAddress(user32, "OpenClipboard");
	PFN_CloseClipboard closeClipboard = (PFN_CloseClipboard) GetProcAddress(user32, "CloseClipboard");
	PFN_GetClipboardData getClipboardData = (PFN_GetClipboardData) GetProcAddress(user32, "GetClipboardData");
	PFN_DragQueryFileA dragQueryFileA = (PFN_DragQueryFileA) GetProcAddress(shell32, "DragQueryFileA");
	if (!openClipboard || !closeClipboard || !getClipboardData || !dragQueryFileA) return std::string();
	if (!openClipboard(NULL)) return std::string();
	HANDLE hdrop = getClipboardData(CF_HDROP);
	std::string result;
	if (hdrop) {
		UINT count = dragQueryFileA((HDROP) hdrop, 0xFFFFFFFFu, NULL, 0);
		if (count > 0) {
			char buf[4096];
			UINT len = dragQueryFileA((HDROP) hdrop, 0, buf, sizeof(buf));
			if (len > 0) result.assign(buf, len);
		}
	}
	closeClipboard();
	return result;
}
#else
// Linux: prefer xclip (X11), fall back to wl-paste (Wayland). Both print
// the clipboard content; a copied file appears as a file:// URI list.
// Best-effort convenience only: menu Load sample works everywhere.
static std::string readCommandOutput(const char* cmd) {
	FILE* p = popen(cmd, "r");
	if (!p) return std::string();
	std::string out;
	char buf[1024];
	size_t n;
	while ((n = std::fread(buf, 1, sizeof(buf), p)) > 0) out.append(buf, n);
	pclose(p);
	return out;
}

static std::string firstLine(const std::string& s) {
	size_t pos = s.find_first_of("\r\n");
	return pos == std::string::npos ? s : s.substr(0, pos);
}

static std::string percentDecode(const std::string& s) {
	std::string out;
	out.reserve(s.size());
	for (size_t i = 0; i < s.size(); i++) {
		if (s[i] == '%' && i + 2 < s.size()) {
			auto hexVal = [](char c) -> int {
				if (c >= '0' && c <= '9') return c - '0';
				if (c >= 'a' && c <= 'f') return c - 'a' + 10;
				if (c >= 'A' && c <= 'F') return c - 'A' + 10;
				return -1;
			};
			int hi = hexVal(s[i + 1]), lo = hexVal(s[i + 2]);
			if (hi >= 0 && lo >= 0) {
				out.push_back((char) (hi * 16 + lo));
				i += 2;
				continue;
			}
		}
		out.push_back(s[i]);
	}
	return out;
}

std::string getClipboardFilePath() {
	std::string text = readCommandOutput("xclip -o -selection clipboard -t text/uri-list 2>/dev/null");
	if (text.empty()) text = readCommandOutput("wl-paste 2>/dev/null");
	if (text.empty()) text = readCommandOutput("xclip -o -selection clipboard 2>/dev/null");
	std::string line = firstLine(text);
	while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) line.pop_back();
	const std::string prefix = "file://";
	if (line.compare(0, prefix.size(), prefix) == 0) {
		std::string rest = line.substr(prefix.size());
		// Strip an optional host component (file://host/path -> /path,
		// file:///path -> /path).
		if (!rest.empty() && rest[0] != '/') {
			size_t slash = rest.find('/');
			rest = (slash == std::string::npos) ? std::string() : rest.substr(slash);
		}
		return percentDecode(rest);
	}
	return line;
}
#endif
#endif
