#include "TrayIcon.h"
#include <strsafe.h>

#pragma comment(lib, "version.lib")

namespace {

	// Top-down 32bpp DIB section. CreateDIBSection zeroes the bits, so the icon
	// starts out fully transparent.
	bool CreateDib32(HDC hdcReference, int width, int height, HBITMAP* bitmap, void** bits) {
		BITMAPINFO bmi = {};
		bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
		bmi.bmiHeader.biWidth = width;
		bmi.bmiHeader.biHeight = -height;
		bmi.bmiHeader.biPlanes = 1;
		bmi.bmiHeader.biBitCount = 32;
		bmi.bmiHeader.biCompression = BI_RGB;

		*bitmap = CreateDIBSection(hdcReference, &bmi, DIB_RGB_COLORS, bits, NULL, 0);
		return *bitmap != NULL && *bits != NULL;
	}

	// BITMAPINFO only declares one palette entry, but a 1bpp DIB needs two, so
	// the palette has to live in a struct that actually has room for both.
	struct MonochromeBitmapInfo {
		BITMAPINFOHEADER header;
		RGBQUAD palette[2];
	};

	// Top-down 1bpp DIB section, used as the icon's AND mask: index 0 is black
	// (draw the colour bitmap), index 1 is white (let the screen show through).
	bool CreateDib1(HDC hdcReference, int width, int height, HBITMAP* bitmap, void** bits) {
		MonochromeBitmapInfo bmi = {};

		bmi.header.biSize = sizeof(BITMAPINFOHEADER);
		bmi.header.biWidth = width;
		bmi.header.biHeight = -height;
		bmi.header.biPlanes = 1;
		bmi.header.biBitCount = 1;
		bmi.header.biCompression = BI_RGB;
		bmi.header.biClrUsed = 2;
		bmi.palette[0] = { 0, 0, 0, 0 };
		bmi.palette[1] = { 255, 255, 255, 0 };

		*bitmap = CreateDIBSection(hdcReference, reinterpret_cast<const BITMAPINFO*>(&bmi),
			DIB_RGB_COLORS, bits, NULL, 0);
		return *bitmap != NULL && *bits != NULL;
	}

	// Relative luminance (Rec. 709) of an sRGB colour: 0.0 is black, 1.0 is white.
	double Luminance(BYTE red, BYTE green, BYTE blue) {
		return (0.2126 * red + 0.7152 * green + 0.0722 * blue) / 255.0;
	}

	// Segoe Fluent Icons code points. Segoe MDL2 Assets, the Windows 10
	// fallback, uses the same values for these three glyphs.
	const wchar_t GLYPH_LINK = L'\xE71B';
	const wchar_t GLYPH_LIGHTNING = L'\xE945';
	const wchar_t GLYPH_POWER = L'\xE7E8';

	std::wstring Glyph(wchar_t code) {
		return std::wstring(1, code);
	}

} // namespace

DWORD TrayIcon::ReadDword(const wchar_t* subKey, const wchar_t* value, DWORD fallback) {
	HKEY hKey = NULL;
	if (RegOpenKeyEx(HKEY_CURRENT_USER, subKey, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
		return fallback;
	}

	DWORD data = 0;
	DWORD size = sizeof(data);
	DWORD type = 0;
	const LSTATUS status = RegQueryValueEx(hKey, value, NULL, &type, reinterpret_cast<LPBYTE>(&data), &size);
	RegCloseKey(hKey);

	if (status != ERROR_SUCCESS || type != REG_DWORD || size != sizeof(data)) {
		return fallback;
	}
	return data;
}

// The icon text has to contrast with whatever the taskbar is painted with. The
// shell gives no API for that, so the closest proxies are, in order: the high
// contrast scheme, the accent colour when it is applied to the taskbar, and
// finally the light/dark system theme.
bool TrayIcon::TaskbarIsDark() {
	HIGHCONTRAST highContrast = { sizeof(highContrast) };
	if (SystemParametersInfo(SPI_GETHIGHCONTRAST, sizeof(highContrast), &highContrast, 0) &&
		(highContrast.dwFlags & HCF_HIGHCONTRASTON)) {
		const COLORREF background = GetSysColor(COLOR_WINDOW);
		return Luminance(GetRValue(background), GetGValue(background), GetBValue(background)) < 0.5;
	}

	if (ReadDword(L"Software\\Microsoft\\Windows\\DWM", L"ColorPrevalence", 0) != 0) {
		const DWORD accent = ReadDword(L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", 0xFFFFFFFF);
		if (accent != 0xFFFFFFFF) {
			// AccentColor is stored as 0xAABBGGRR.
			const BYTE blue = static_cast<BYTE>(accent & 0xFF);
			const BYTE green = static_cast<BYTE>((accent >> 8) & 0xFF);
			const BYTE red = static_cast<BYTE>((accent >> 16) & 0xFF);
			return Luminance(red, green, blue) < 0.5;
		}
	}

	// SystemUsesLightTheme drives the taskbar; a missing value means light.
	return ReadDword(L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
		L"SystemUsesLightTheme", 1) == 0;
}

void TrayIcon::RefreshForTheme() {
	const bool dark = TaskbarIsDark();
	if (dark == darkTaskbar) {
		return; // colour would not change, skip the shell round trip
	}
	darkTaskbar = dark;
	UpdateVolumeIcon(lastVolume, lastMuted);
}

TrayIcon::TrayIcon(HINSTANCE hInstance) {
	// Registration window class
	const wchar_t CLASS_NAME[] = L"TrayIconWindowClass";

	WNDCLASS wc = { };
	wc.lpfnWndProc = WindowProc;
	wc.hInstance = hInstance;
	wc.lpszClassName = CLASS_NAME;

	RegisterClass(&wc);

	hwnd = CreateWindowEx(
		0,
		CLASS_NAME,
		L"Tray Icon Window",
		WS_OVERLAPPEDWINDOW,
		CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
		NULL,
		NULL,
		hInstance,
		NULL
	);

	// Set user data to access TrayIcon instance in WindowProc
	SetWindowLongPtr(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));

	ShowWindow(hwnd, SW_HIDE); // Hide Window

	ZeroMemory(&nid, sizeof(nid));
	nid.cbSize = sizeof(NOTIFYICONDATA);
	nid.hWnd = hwnd;
	nid.uID = 1;
	nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
	nid.uCallbackMessage = WM_APP + 1; // Set a custom message ID for tray notifications

	hCurrentIcon = NULL;

	lastVolume = -1;
	lastMuted = FALSE;
	darkTaskbar = TaskbarIsDark();

	TCHAR exePath[MAX_PATH];
	GetModuleFileName(NULL, exePath, MAX_PATH);

	sr = new StartupRegistry(L"TrayVol", exePath);
}

TrayIcon::~TrayIcon() {
	if (hCurrentIcon) {
		DestroyIcon(hCurrentIcon);  // Release current icon
	}
	Shell_NotifyIcon(NIM_DELETE, &nid); // Delete tray icon
}

void TrayIcon::Create() {
	HRESULT result = StringCchCopyW(nid.szTip, ARRAYSIZE(nid.szTip), L"Volume: Loading...");
	if (FAILED(result)) {
		MessageBox(NULL, L"Failed to copy string to szTip", L"Error", MB_OK);
		return;
	}

	hCurrentIcon = CreateIconWithText(-1, false);
	nid.hIcon = hCurrentIcon;

	// Add to tray
	if (!Shell_NotifyIcon(NIM_ADD, &nid)) {
		MessageBox(NULL, L"Failed to add tray icon", L"Error", MB_OK);
	}
}

void TrayIcon::UpdateVolumeIcon(int volume, BOOL isMuted) {
	// Remember the state so a theme change can redraw the same icon.
	lastVolume = volume;
	lastMuted = isMuted;

	// Update prompt text
	wchar_t tipText[64];
	if (isMuted) {
		swprintf(tipText, 64, L"Volume: Muted");
	}
	else {
		swprintf(tipText, 64, L"Volume: %d%%", volume);
	}
	StringCchCopyW(nid.szTip, ARRAYSIZE(nid.szTip), tipText);

	if (hCurrentIcon) {
		DestroyIcon(hCurrentIcon); // Release current icon
	}

	// Update tray icon
	hCurrentIcon = CreateIconWithText(volume, isMuted);
	nid.hIcon = hCurrentIcon;

	Shell_NotifyIcon(NIM_MODIFY, &nid);
}

HICON TrayIcon::CreateIconWithText(int volume, BOOL isMuted) {
	// Ask the shell how big a tray icon is on this display instead of assuming
	// 32x32, so the glyph is drawn at its final size rather than being scaled.
	int iconWidth = GetSystemMetrics(SM_CXSMICON);
	int iconHeight = GetSystemMetrics(SM_CYSMICON);
	if (iconWidth < 16) { iconWidth = 16; }
	if (iconHeight < 16) { iconHeight = 16; }

	// Set text format
	wchar_t text[10];
	if (volume >= 100) {
		wcscpy_s(text, L"F");
	}
	else if (volume < 0) {
		wcscpy_s(text, L"N");
	}
	else {
		swprintf(text, sizeof(text) / sizeof(wchar_t), L"%d", volume);
	}

	HDC hdcScreen = GetDC(NULL);
	if (!hdcScreen) {
		return NULL;
	}

	HBITMAP hGlyphBitmap = NULL;
	HBITMAP hColorBitmap = NULL;
	HBITMAP hMaskBitmap = NULL;
	void* glyphBits = NULL;
	void* colorBits = NULL;
	void* maskBits = NULL;
	HICON hIcon = NULL;

	if (CreateDib32(hdcScreen, iconWidth, iconHeight, &hGlyphBitmap, &glyphBits) &&
		CreateDib32(hdcScreen, iconWidth, iconHeight, &hColorBitmap, &colorBits) &&
		CreateDib1(hdcScreen, iconWidth, iconHeight, &hMaskBitmap, &maskBits)) {

		// Render the glyph as white on black; the grey levels become the alpha
		// channel later, which keeps the antialiased edges of the text.
		HDC hdc = CreateCompatibleDC(hdcScreen);
		if (hdc) {
			HGDIOBJ hOldGlyphBitmap = SelectObject(hdc, hGlyphBitmap);
			SetBkMode(hdc, TRANSPARENT);
			SetTextColor(hdc, RGB(255, 255, 255));

			// Use the largest font that still fits inside the tile, so "100"-style
			// values stay legible on a 16x16 tray icon.
			HFONT hFont = NULL;
			SIZE textSize = {};
			for (int fontHeight = iconHeight; fontHeight >= 6; --fontHeight) {
				HFONT hCandidate = CreateFont(fontHeight, 0, 0, 0,
					FW_BOLD, FALSE, FALSE, FALSE,
					DEFAULT_CHARSET, OUT_TT_PRECIS,
					CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
					VARIABLE_PITCH, L"Arial");
				if (!hCandidate) {
					break;
				}

				HGDIOBJ hOldFont = SelectObject(hdc, hCandidate);
				GetTextExtentPoint32(hdc, text, static_cast<int>(wcslen(text)), &textSize);
				SelectObject(hdc, hOldFont);

				// Keep a one pixel margin so the glyph never touches the tile edge
				if (textSize.cx <= iconWidth - 2 && textSize.cy <= iconHeight) {
					hFont = hCandidate;
					break;
				}
				DeleteObject(hCandidate);
			}

			if (hFont) {
				HGDIOBJ hOldFont = SelectObject(hdc, hFont);
				// TextOut, not DrawText: GDI's text layout path costs a few hundred
				// KB of private bytes per process, and the centred position is
				// already known from the fit loop above.
				TextOut(hdc, (iconWidth - textSize.cx) / 2, (iconHeight - textSize.cy) / 2,
					text, static_cast<int>(wcslen(text)));
				SelectObject(hdc, hOldFont);
				DeleteObject(hFont);
			}

			SelectObject(hdc, hOldGlyphBitmap);
			DeleteDC(hdc);
		}

		// 1. Colour bitmap: straight alpha BGRA, tinted with a colour that
		//    contrasts with the taskbar.
		// 2. AND mask: only the pixels that carry ink are opaque; everything else
		//    is transparent, which also covers renderers that ignore the alpha
		//    channel of a 32bpp icon.
		BYTE inkRed = darkTaskbar ? 255 : 0;
		BYTE inkGreen = darkTaskbar ? 255 : 0;
		BYTE inkBlue = darkTaskbar ? 255 : 0;
		if (isMuted) {
			// A red that keeps its contrast on either taskbar colour.
			inkRed = darkTaskbar ? 255 : 201;
			inkGreen = darkTaskbar ? 99 : 42;
			inkBlue = darkTaskbar ? 99 : 42;
		}
		const BYTE* glyph = static_cast<const BYTE*>(glyphBits);
		BYTE* color = static_cast<BYTE*>(colorBits);
		BYTE* mask = static_cast<BYTE*>(maskBits);
		const int maskStride = ((iconWidth + 31) / 32) * 4;

		memset(mask, 0xFF, static_cast<size_t>(maskStride) * iconHeight);

		for (int y = 0; y < iconHeight; ++y) {
			for (int x = 0; x < iconWidth; ++x) {
				const size_t pixel = static_cast<size_t>(y) * iconWidth + x;
				const BYTE coverage = glyph[pixel * 4]; // white glyph on black, channels are equal

				color[pixel * 4 + 0] = coverage ? inkBlue : 0;
				color[pixel * 4 + 1] = coverage ? inkGreen : 0;
				color[pixel * 4 + 2] = coverage ? inkRed : 0;
				color[pixel * 4 + 3] = coverage;

				if (coverage >= 128) {
					mask[y * maskStride + (x >> 3)] &= static_cast<BYTE>(~(0x80 >> (x & 7)));
				}
			}
		}

		ICONINFO iconInfo = {};
		iconInfo.fIcon = TRUE;
		iconInfo.hbmMask = hMaskBitmap;
		iconInfo.hbmColor = hColorBitmap;

		hIcon = CreateIconIndirect(&iconInfo);
	}

	DeleteObject(hGlyphBitmap);
	DeleteObject(hColorBitmap);
	DeleteObject(hMaskBitmap);

	ReleaseDC(NULL, hdcScreen);

	return hIcon;
}

void TrayIcon::ShowContextMenu() {
	POINT pt;
	GetCursorPos(&pt);

	// The menu is rebuilt for every show so the auto-start check reflects the
	// registry even when it was changed outside of this process.
	std::vector<MenuItem> items;
	items.push_back(MenuItem(2, Glyph(GLYPH_LINK), L"GitHub"));
	items.push_back(MenuItem(3, L"", L"Version: " + GetVersionString(), true));
	items.push_back(MenuItem());

	MenuItem startup(4, Glyph(GLYPH_LIGHTNING), L"Auto-start");
	startup.checkable = true;
	startup.checked = sr->GetStartupState();
	items.push_back(startup);

	items.push_back(MenuItem());
	items.push_back(MenuItem(1, Glyph(GLYPH_POWER), L"Exit"));

	const UINT command = menu.Show(nid.hWnd, items, pt);
	if (command != 0) {
		PostMessage(nid.hWnd, WM_COMMAND, command, 0);
	}
}

void TrayIcon::ChangeStartup() {
	if (sr->GetStartupState()) {
		if (!sr->RemoveStartup()) {
			MessageBox(NULL, L"Unable to remove startup configuration", L"Error", MB_OK);
		}
	}
	else {
		if (!sr->SetStartup()) {
			MessageBox(NULL, L"Unable to set startup on boot", L"Error", MB_OK);
		}
	}
}

std::wstring TrayIcon::GetVersionString() {
	DWORD verHandle = 0;
	DWORD verSize = GetFileVersionInfoSize(L"TrayVol.exe", &verHandle);

	if (verSize == 0) {
		return L"Unknown";
	}

	std::vector<BYTE> verData(verSize);
	if (!GetFileVersionInfo(L"TrayVol.exe", verHandle, verSize, verData.data())) {
		return L"Unknown";
	}

	VS_FIXEDFILEINFO* fileInfo;
	UINT fileInfoSize;

	if (!VerQueryValue(verData.data(), L"\\", (LPVOID*)&fileInfo, &fileInfoSize)) {
		return L"Unknown";
	}

	int major = HIWORD(fileInfo->dwFileVersionMS);
	int minor = LOWORD(fileInfo->dwFileVersionMS);
	int build = HIWORD(fileInfo->dwFileVersionLS);

	return std::to_wstring(major) + L"." + std::to_wstring(minor) + L"." + std::to_wstring(build);
}

LRESULT CALLBACK TrayIcon::WindowProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
	switch (uMsg) {
	case WM_APP + 1: // Custom message for tray icon notifications
		if (lParam == WM_RBUTTONUP) { // Right-click event
			TrayIcon* trayIcon = reinterpret_cast<TrayIcon*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
			if (trayIcon) {
				trayIcon->ShowContextMenu(); // Show context menu
			}
		}
		break;
	case WM_COMMAND:
		switch (LOWORD(wParam)) {
		case 1: // Exit
			PostQuitMessage(0);
			break;
		case 2:
			ShellExecute(NULL, L"open", L"https://github.com/dragonish/TrayVol", NULL, NULL, SW_SHOWNORMAL);
			break;
		case 4:
			TrayIcon* trayIcon = reinterpret_cast<TrayIcon*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
			if (trayIcon) {
				trayIcon->ChangeStartup();
			}
			break;
		}
		break;
	case WM_SETTINGCHANGE:
		// Switching between the light and dark theme is broadcast with this
		// lParam; other setting changes are ignored.
		if (lParam && lstrcmpiW(reinterpret_cast<LPCWSTR>(lParam), L"ImmersiveColorSet") == 0) {
			TrayIcon* trayIcon = reinterpret_cast<TrayIcon*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
			if (trayIcon) {
				trayIcon->RefreshForTheme();
			}
		}
		break;
	case WM_SYSCOLORCHANGE:            // high contrast / classic colour scheme switched
	case WM_THEMECHANGED:
	case WM_DWMCOLORIZATIONCOLORCHANGED: // accent colour changed
		{
			TrayIcon* trayIcon = reinterpret_cast<TrayIcon*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
			if (trayIcon) {
				trayIcon->RefreshForTheme();
			}
		}
		break;
	case WM_DESTROY:
		PostQuitMessage(0);
		break;
	default:
		return DefWindowProc(hWnd, uMsg, wParam, lParam);
	}
	return 0;
}
