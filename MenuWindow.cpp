#include "MenuWindow.h"
#include <dwmapi.h>
#include <windowsx.h>
#include <utility>

#pragma comment(lib, "dwmapi.lib")

namespace {

	const wchar_t CLASS_NAME[] = L"MenuWindowClass";

	// DWM attributes added after the SDK this project targets, so they are
	// declared locally instead of depending on newer headers.
	const DWORD ATTR_CORNER_PREFERENCE = 33;
	const DWORD ATTR_BORDER_COLOR = 34;
	const int CORNER_ROUND = 2;
	const int CORNER_DO_NOT_ROUND = 1;
	const DWORD COLOR_NONE = 0xFFFFFFFE;

	const wchar_t* const UI_FACES[] = { L"Segoe UI Variable Text", L"Segoe UI" };
	const wchar_t* const GLYPH_FACES[] = { L"Segoe Fluent Icons", L"Segoe MDL2 Assets" };

	// A window that holds the mouse capture does not receive WM_SETCURSOR, so
	// the class cursor is never applied and the pointer keeps whatever shape the
	// system left there while the capture began (the idle cursor is IDC_WAIT).
	// The arrow therefore has to be restored whenever a mouse message arrives.
	HCURSOR ArrowCursor() {
		static HCURSOR cursor = LoadCursor(NULL, IDC_ARROW);
		return cursor;
	}

	DWORD ReadDword(const wchar_t* subKey, const wchar_t* value, DWORD fallback) {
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

	double RelativeLuminance(COLORREF colour) {
		return (0.2126 * GetRValue(colour) + 0.7152 * GetGValue(colour) + 0.0722 * GetBValue(colour)) / 255.0;
	}

	BYTE Blend(BYTE from, BYTE to, double amount) {
		return static_cast<BYTE>(from + (to - from) * amount + 0.5);
	}

	// The accent colour is often a neutral grey that disappears against the menu
	// background, so the check mark keeps the accent hue but is pushed towards
	// white or black until it has a usable contrast ratio (WCAG 4.5:1).
	COLORREF ContrastingAccent(COLORREF accent, COLORREF background) {
		const double backgroundLuminance = RelativeLuminance(background);
		const double accentLuminance = RelativeLuminance(accent);
		const double ratio = 4.5;

		double target = 0.0;
		if (backgroundLuminance < 0.5) {
			target = ratio * (backgroundLuminance + 0.05) - 0.05;
			if (accentLuminance >= target) {
				return accent;
			}
		}
		else {
			target = (backgroundLuminance + 0.05) / ratio - 0.05;
			if (accentLuminance <= target) {
				return accent;
			}
		}

		if (target < 0.0) {
			target = 0.0;
		}
		if (target > 0.95) {
			target = 0.95;
		}

		if (backgroundLuminance < 0.5) {
			const double amount = (target - accentLuminance) / (1.0 - accentLuminance);
			return RGB(Blend(GetRValue(accent), 255, amount),
				Blend(GetGValue(accent), 255, amount),
				Blend(GetBValue(accent), 255, amount));
		}

		const double amount = (accentLuminance - target) / accentLuminance;
		return RGB(Blend(GetRValue(accent), 0, amount),
			Blend(GetGValue(accent), 0, amount),
			Blend(GetBValue(accent), 0, amount));
	}

	bool HighContrastOn() {
		HIGHCONTRAST highContrast = { sizeof(highContrast), 0, NULL };
		if (!SystemParametersInfo(SPI_GETHIGHCONTRAST, sizeof(highContrast), &highContrast, 0)) {
			return false;
		}
		return (highContrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
	}

	UINT DpiForWindow(HWND hwnd) {
		using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
		static GetDpiForWindowFn getDpiForWindow = reinterpret_cast<GetDpiForWindowFn>(
			GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));

		if (getDpiForWindow) {
			const UINT dpi = getDpiForWindow(hwnd);
			if (dpi != 0) {
				return dpi;
			}
		}

		HDC screen = GetDC(NULL);
		if (!screen) {
			return 96;
		}
		const int dpi = GetDeviceCaps(screen, LOGPIXELSX);
		ReleaseDC(NULL, screen);
		return dpi > 0 ? static_cast<UINT>(dpi) : 96;
	}

	// CreateFont silently substitutes a different face when the requested one is
	// missing, so the substitution is detected by asking the selected font what
	// it actually is. That keeps Segoe UI Variable on Windows 11 and Segoe UI on
	// Windows 10 without linking to a font enumeration helper.
	HFONT CreateUiFont(const wchar_t* const* faces, int faceCount, int pixelHeight, int weight) {
		if (pixelHeight <= 0) {
			return NULL;
		}

		HDC screen = GetDC(NULL);
		if (!screen) {
			return NULL;
		}

		HFONT result = NULL;
		for (int i = 0; i < faceCount && !result; ++i) {
			HFONT font = CreateFontW(-pixelHeight, 0, 0, 0, weight, FALSE, FALSE, FALSE,
				DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
				DEFAULT_PITCH, faces[i]);
			if (!font) {
				continue;
			}

			wchar_t actual[LF_FACESIZE] = {};
			HGDIOBJ previous = SelectObject(screen, font);
			GetTextFaceW(screen, LF_FACESIZE, actual);
			SelectObject(screen, previous);

			if (_wcsicmp(actual, faces[i]) == 0) {
				result = font;
			}
			else {
				DeleteObject(font);
			}
		}

		ReleaseDC(NULL, screen);
		return result;
	}

} // namespace

MenuItem::MenuItem()
	: id(0), caption(false), enabled(false), checkable(false), checked(false) {
}

MenuItem::MenuItem(UINT id, std::wstring glyph, std::wstring text, bool caption)
	: id(id), glyph(std::move(glyph)), text(std::move(text)), caption(caption),
	enabled(!caption), checkable(false), checked(false) {
}

MenuWindow::MenuWindow()
	: hwnd(NULL), chosen(0), hot(-1), closing(false), highContrast(false), dpi(96), width(0), height(0),
	paddingX(0), paddingY(0), highlightInset(0), rowHeight(0), iconSize(0), iconGap(0),
	separatorHeight(0), separatorInset(0), cornerRadius(0),
	background(0), border(0), text(0), caption(0), hover(0), hotText(0), separator(0), accent(0),
	fontText(NULL), fontCaption(NULL), fontGlyph(NULL) {
}

MenuWindow::~MenuWindow() {
	if (hwnd) {
		DestroyWindow(hwnd);
		hwnd = NULL;
	}
	if (fontText) {
		DeleteObject(fontText);
	}
	if (fontCaption) {
		DeleteObject(fontCaption);
	}
	if (fontGlyph) {
		DeleteObject(fontGlyph);
	}
}

int MenuWindow::Scale(int value) const {
	return MulDiv(value, static_cast<int>(dpi), 96);
}

void MenuWindow::Prepare() {
	// Metrics of a Windows 11 context menu at 100%: 32px rows, a 16px icon
	// column inset by 12px, and a 12px gap before the label.
	paddingX = Scale(12);
	paddingY = Scale(4);
	highlightInset = Scale(4);
	rowHeight = Scale(32);
	iconSize = Scale(16);
	iconGap = Scale(12);
	separatorHeight = Scale(9);
	separatorInset = Scale(8);
	cornerRadius = Scale(8);

	highContrast = HighContrastOn();
	if (highContrast) {
		background = GetSysColor(COLOR_MENU);
		text = GetSysColor(COLOR_MENUTEXT);
		caption = GetSysColor(COLOR_GRAYTEXT);
		hover = GetSysColor(COLOR_HIGHLIGHT);
		hotText = GetSysColor(COLOR_HIGHLIGHTTEXT);
		border = GetSysColor(COLOR_WINDOWFRAME);
		separator = GetSysColor(COLOR_3DSHADOW);
		accent = GetSysColor(COLOR_HIGHLIGHT);
	}
	else {
		// The shell menus follow the system theme, not the app theme.
		const bool dark = ReadDword(L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
			L"SystemUsesLightTheme", 1) == 0;
		if (dark) {
			background = RGB(0x2B, 0x2B, 0x2B);
			border = RGB(0x40, 0x40, 0x40);
			text = RGB(0xFF, 0xFF, 0xFF);
			caption = RGB(0xB4, 0xB4, 0xB4);
			hover = RGB(0x3A, 0x3A, 0x3A);
			hotText = RGB(0xFF, 0xFF, 0xFF);
			separator = RGB(0x3D, 0x3D, 0x3D);
		}
		else {
			background = RGB(0xF3, 0xF3, 0xF3);
			border = RGB(0xE1, 0xE1, 0xE1);
			text = RGB(0x1A, 0x1A, 0x1A);
			caption = RGB(0x5D, 0x5D, 0x5D);
			hover = RGB(0xE8, 0xE8, 0xE8);
			hotText = RGB(0x1A, 0x1A, 0x1A);
			separator = RGB(0xDD, 0xDD, 0xDD);
		}

		// AccentColor is stored as 0xAABBGGRR, the same value the tray icon
		// already reads for the taskbar tint.
		const DWORD value = ReadDword(L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", 0xFFFFFFFF);
		if (value != 0xFFFFFFFF) {
			accent = RGB((value >> 16) & 0xFF, (value >> 8) & 0xFF, value & 0xFF);
		}
		else {
			accent = GetSysColor(COLOR_HIGHLIGHT);
		}

		accent = ContrastingAccent(accent, background);
	}

	if (fontText) {
		DeleteObject(fontText);
	}
	if (fontCaption) {
		DeleteObject(fontCaption);
	}
	if (fontGlyph) {
		DeleteObject(fontGlyph);
	}

	fontText = CreateUiFont(UI_FACES, static_cast<int>(ARRAYSIZE(UI_FACES)), Scale(14), FW_NORMAL);
	fontCaption = CreateUiFont(UI_FACES, static_cast<int>(ARRAYSIZE(UI_FACES)), Scale(12), FW_NORMAL);
	fontGlyph = CreateUiFont(GLYPH_FACES, static_cast<int>(ARRAYSIZE(GLYPH_FACES)), iconSize, FW_NORMAL);

	// CreateFont only fails for a bad height, but falling back to the stock font
	// keeps the menu drawable instead of selecting a NULL font.
	if (!fontText) {
		fontText = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
	}
	if (!fontCaption) {
		fontCaption = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
	}
	if (!fontGlyph) {
		fontGlyph = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
	}
}

void MenuWindow::BuildRows() {
	rows.clear();
	rows.reserve(items.size());

	int contentWidth = 0;
	int top = paddingY;

	HDC screen = GetDC(NULL);
	HGDIOBJ previous = screen ? SelectObject(screen, fontText) : NULL;

	for (const MenuItem& item : items) {
		const int itemHeight = item.id == 0 ? separatorHeight : rowHeight;

		RECT row = { 0, top, 0, top + itemHeight };
		rows.push_back(row);
		top += itemHeight;

		if (!screen || item.id == 0 || item.text.empty()) {
			continue;
		}

		SelectObject(screen, item.caption ? fontCaption : fontText);
		SIZE textSize = {};
		if (GetTextExtentPoint32W(screen, item.text.c_str(),
			static_cast<int>(item.text.size()), &textSize)) {
			const int textWidth = paddingX + iconSize + iconGap + textSize.cx + paddingX;
			if (textWidth > contentWidth) {
				contentWidth = textWidth;
			}
		}
	}

	if (screen) {
		if (previous) {
			SelectObject(screen, previous);
		}
		ReleaseDC(NULL, screen);
	}

	const int minWidth = Scale(184);
	width = contentWidth > minWidth ? contentWidth : minWidth;
	height = top + paddingY;

	for (RECT& row : rows) {
		row.right = width;
	}
}

void MenuWindow::Place(POINT anchor) {
	MONITORINFO info = { sizeof(info) };
	if (!GetMonitorInfo(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &info)) {
		SetWindowPos(hwnd, HWND_TOPMOST, anchor.x, anchor.y, width, height,
			SWP_NOACTIVATE | SWP_NOOWNERZORDER);
		return;
	}

	const RECT& work = info.rcWork;

	// Bottom aligned at the cursor, the way TPM_BOTTOMALIGN placed the old
	// menu, then flipped below the cursor when the taskbar leaves no room.
	int x = anchor.x;
	int y = anchor.y - height;
	if (y < work.top) {
		y = anchor.y;
	}
	if (y + height > work.bottom) {
		y = work.bottom - height;
	}
	if (x + width > work.right) {
		x = work.right - width;
	}
	if (x < work.left) {
		x = work.left;
	}
	if (y < work.top) {
		y = work.top;
	}

	SetWindowPos(hwnd, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

void MenuWindow::ApplyWindowChrome() {
	// Windows 11 rounds and shadows top level windows in DWM. Older versions
	// reject the attribute and get an explicit region instead, which is aliased
	// but keeps the corners from being painted as solid squares.
	const int preference = highContrast ? CORNER_DO_NOT_ROUND : CORNER_ROUND;
	const HRESULT result = DwmSetWindowAttribute(hwnd, ATTR_CORNER_PREFERENCE,
		&preference, sizeof(preference));

	// A dark or light custom menu should not inherit the shell's own hairline
	// border on top of the one painted along the rounded outline.
	const DWORD borderColor = COLOR_NONE;
	DwmSetWindowAttribute(hwnd, ATTR_BORDER_COLOR, &borderColor, sizeof(borderColor));

	if (FAILED(result) && !highContrast) {
		HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1,
			cornerRadius * 2, cornerRadius * 2);
		if (region && !SetWindowRgn(hwnd, region, TRUE)) {
			DeleteObject(region);
		}
	}
}

void MenuWindow::Paint(HDC hdc) {
	RECT client = { 0, 0, width, height };
	HBRUSH backgroundBrush = CreateSolidBrush(background);
	if (backgroundBrush) {
		FillRect(hdc, &client, backgroundBrush);
		DeleteObject(backgroundBrush);
	}

	SetBkMode(hdc, TRANSPARENT);

	for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
		PaintRow(hdc, i);
	}

	HPEN borderPen = CreatePen(PS_SOLID, 1, border);
	if (borderPen) {
		HGDIOBJ previousPen = SelectObject(hdc, borderPen);
		HGDIOBJ previousBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
		RoundRect(hdc, 0, 0, width, height, cornerRadius * 2, cornerRadius * 2);
		SelectObject(hdc, previousBrush);
		SelectObject(hdc, previousPen);
		DeleteObject(borderPen);
	}
}

void MenuWindow::PaintRow(HDC hdc, int index) {
	const MenuItem& item = items[index];
	const RECT& row = rows[index];

	if (item.id == 0) {
		const int y = row.top + (row.bottom - row.top) / 2;
		RECT line = { paddingX + separatorInset, y, width - paddingX - separatorInset, y + 1 };
		HBRUSH brush = CreateSolidBrush(separator);
		if (brush) {
			FillRect(hdc, &line, brush);
			DeleteObject(brush);
		}
		return;
	}

	const bool isHot = index == hot && item.enabled;
	if (isHot) {
		RECT highlight = { highlightInset, row.top + Scale(1),
			width - highlightInset, row.bottom - Scale(1) };
		HBRUSH brush = CreateSolidBrush(hover);
		if (brush) {
			HGDIOBJ previousBrush = SelectObject(hdc, brush);
			HGDIOBJ previousPen = SelectObject(hdc, GetStockObject(NULL_PEN));
			RoundRect(hdc, highlight.left, highlight.top, highlight.right, highlight.bottom,
				Scale(8), Scale(8));
			SelectObject(hdc, previousPen);
			SelectObject(hdc, previousBrush);
			DeleteObject(brush);
		}
	}

	const COLORREF textColor = highContrast && isHot ? hotText : (item.enabled ? text : caption);

	// A checked entry shows the accent coloured check in the icon column; the
	// icon itself only appears while the entry is not checked.
	static const wchar_t CHECK_GLYPH[] = L"\xE73E";
	const wchar_t* glyph = item.checkable && item.checked ? CHECK_GLYPH : item.glyph.c_str();
	if (*glyph != L'\0') {
		HGDIOBJ previousFont = SelectObject(hdc, fontGlyph);
		SIZE glyphSize = {};
		if (GetTextExtentPoint32W(hdc, glyph, 1, &glyphSize)) {
			const int x = paddingX + (iconSize - glyphSize.cx) / 2;
			const int y = row.top + ((row.bottom - row.top) - glyphSize.cy) / 2;
			SetTextColor(hdc, item.checkable && item.checked ? accent : textColor);
			TextOutW(hdc, x, y, glyph, 1);
		}
		SelectObject(hdc, previousFont);
	}

	if (item.text.empty()) {
		return;
	}

	HGDIOBJ previousFont = SelectObject(hdc, item.caption ? fontCaption : fontText);
	SIZE textSize = {};
	if (GetTextExtentPoint32W(hdc, item.text.c_str(),
		static_cast<int>(item.text.size()), &textSize)) {
		const int x = paddingX + iconSize + iconGap;
		const int y = row.top + ((row.bottom - row.top) - textSize.cy) / 2;
		SetTextColor(hdc, textColor);
		TextOutW(hdc, x, y, item.text.c_str(), static_cast<int>(item.text.size()));
	}
	SelectObject(hdc, previousFont);
}

int MenuWindow::HitTest(POINT pt) const {
	if (pt.x < 0 || pt.x >= width) {
		return -1;
	}
	for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
		if (pt.y >= rows[i].top && pt.y < rows[i].bottom) {
			return i;
		}
	}
	return -1;
}

void MenuWindow::SetHot(int index) {
	if (index == hot) {
		return;
	}
	hot = index;
	if (hwnd) {
		InvalidateRect(hwnd, NULL, FALSE);
	}
}

void MenuWindow::MoveHot(int delta) {
	const int count = static_cast<int>(items.size());
	if (count == 0) {
		return;
	}

	int index = hot;
	if (index < 0) {
		index = delta > 0 ? -1 : count;
	}

	for (int step = 0; step < count; ++step) {
		index += delta;
		if (index < 0) {
			index = count - 1;
		}
		if (index >= count) {
			index = 0;
		}
		if (items[index].id != 0 && items[index].enabled) {
			SetHot(index);
			return;
		}
	}
}

void MenuWindow::SelectEdge(bool first) {
	const int count = static_cast<int>(items.size());
	for (int step = 0; step < count; ++step) {
		const int index = first ? step : count - 1 - step;
		if (items[index].id != 0 && items[index].enabled) {
			SetHot(index);
			return;
		}
	}
}

void MenuWindow::ActivateHot() {
	if (hot >= 0 && hot < static_cast<int>(items.size())) {
		const MenuItem& item = items[hot];
		if (item.id != 0 && item.enabled) {
			chosen = item.id;
		}
	}
	Dismiss();
}

void MenuWindow::Dismiss() {
	if (hwnd && !closing) {
		// DestroyWindow sends WM_KILLFOCUS before WM_DESTROY, and that handler
		// would otherwise try to dismiss the window a second time.
		closing = true;
		DestroyWindow(hwnd);
		closing = false;
	}
}

UINT MenuWindow::Show(HWND owner, std::vector<MenuItem> items, POINT anchor) {
	if (hwnd) {
		Dismiss();
	}

	this->items = std::move(items);
	chosen = 0;
	hot = -1;
	closing = false;

	WNDCLASSEX windowClass = {};
	windowClass.cbSize = sizeof(windowClass);
	windowClass.style = CS_DROPSHADOW; // fallback for systems without a DWM shadow
	windowClass.lpfnWndProc = WindowProc;
	windowClass.hInstance = GetModuleHandle(NULL);
	windowClass.hCursor = LoadCursor(NULL, IDC_ARROW);
	windowClass.lpszClassName = CLASS_NAME;
	RegisterClassEx(&windowClass);

	hwnd = CreateWindowEx(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, CLASS_NAME, L"", WS_POPUP,
		anchor.x, anchor.y, 1, 1, owner, NULL, windowClass.hInstance, this);
	if (!hwnd) {
		return 0;
	}

	dpi = DpiForWindow(hwnd);
	Prepare();
	BuildRows();
	Place(anchor);
	ApplyWindowChrome();

	// The tray click normally leaves this process in the foreground. The menu
	// itself takes the activation so it can receive the keyboard, while the
	// mouse capture makes clicks that land outside of it arrive here, where they
	// dismiss the menu instead of leaking to whatever is underneath.
	SetForegroundWindow(owner);
	ShowWindow(hwnd, SW_SHOW);
	SetForegroundWindow(hwnd);
	UpdateWindow(hwnd);
	SetFocus(hwnd);
	SetCapture(hwnd);
	SetCursor(ArrowCursor());

	MSG message = {};
	while (IsWindow(hwnd) && GetMessage(&message, NULL, 0, 0) > 0) {
		TranslateMessage(&message);
		DispatchMessage(&message);
	}

	if (message.message == WM_QUIT) {
		PostQuitMessage(static_cast<int>(message.wParam));
	}

	const UINT result = chosen;
	if (hwnd) {
		if (GetCapture() == hwnd) {
			ReleaseCapture();
		}
		DestroyWindow(hwnd);
		hwnd = NULL;
	}
	return result;
}

LRESULT CALLBACK MenuWindow::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
	MenuWindow* self = reinterpret_cast<MenuWindow*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));

	if (message == WM_NCCREATE) {
		self = static_cast<MenuWindow*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
		SetWindowLongPtr(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
	}

	// WM_CREATE arrives before Show() has stored the window handle in the
	// instance, and WM_NCDESTROY arrives after WM_DESTROY cleared it.
	if (!self || message == WM_NCCREATE || message == WM_CREATE || message == WM_NCDESTROY) {
		return DefWindowProc(hwnd, message, wParam, lParam);
	}

	return self->HandleMessage(message, wParam, lParam);
}

LRESULT MenuWindow::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
	switch (message) {
	case WM_ERASEBKGND:
		return 1;

	case WM_PAINT:
		{
			PAINTSTRUCT paint = {};
			HDC hdc = BeginPaint(hwnd, &paint);
			if (!hdc) {
				return 0;
			}

			// Double buffered: the rows change on every hover, and painting
			// straight to the window would flicker.
			HDC memory = CreateCompatibleDC(hdc);
			HBITMAP bitmap = CreateCompatibleBitmap(hdc, width, height);
			if (memory && bitmap) {
				HGDIOBJ previous = SelectObject(memory, bitmap);
				Paint(memory);
				BitBlt(hdc, 0, 0, width, height, memory, 0, 0, SRCCOPY);
				SelectObject(memory, previous);
			}
			if (bitmap) {
				DeleteObject(bitmap);
			}
			if (memory) {
				DeleteDC(memory);
			}

			EndPaint(hwnd, &paint);
		}
		return 0;

	case WM_MOUSEMOVE:
		{
			SetCursor(ArrowCursor());
			POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
			int index = HitTest(pt);
			if (index >= 0 && (items[index].id == 0 || !items[index].enabled)) {
				index = -1;
			}
			SetHot(index);
		}
		return 0;

	case WM_LBUTTONDOWN:
	case WM_LBUTTONDBLCLK:
	case WM_RBUTTONDOWN:
	case WM_MBUTTONDOWN:
		return 0;

	case WM_LBUTTONUP:
		{
			POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
			const int index = HitTest(pt);
			if (index >= 0 && items[index].id != 0 && items[index].enabled) {
				chosen = items[index].id;
			}
			Dismiss();
		}
		return 0;

	case WM_RBUTTONUP:
	case WM_MBUTTONUP:
		Dismiss();
		return 0;

	case WM_MOUSEWHEEL:
		return 0;

	case WM_KEYDOWN:
		switch (wParam) {
		case VK_ESCAPE:
			Dismiss();
			return 0;
		case VK_RETURN:
		case VK_SPACE:
			ActivateHot();
			return 0;
		case VK_UP:
			MoveHot(-1);
			return 0;
		case VK_DOWN:
			MoveHot(1);
			return 0;
		case VK_HOME:
			SelectEdge(true);
			return 0;
		case VK_END:
			SelectEdge(false);
			return 0;
		case VK_TAB:
		case VK_LEFT:
		case VK_RIGHT:
			return 0;
		default:
			return 0;
		}

	case WM_SYSKEYDOWN:
		if (wParam == VK_F4 && (GetKeyState(VK_MENU) & 0x8000)) {
			Dismiss();
		}
		return 0;

	case WM_ACTIVATEAPP:
		// Switching to another application (Alt+Tab, a window taking the
		// foreground) is how a shell menu closes as well.
		if (wParam == FALSE) {
			Dismiss();
		}
		return 0;

	case WM_CAPTURECHANGED:
		// Another window took the mouse, so clicks outside would no longer
		// reach this window and the menu could never be dismissed.
		Dismiss();
		return 0;

	case WM_SETCURSOR:
		SetCursor(ArrowCursor());
		return TRUE;

	case WM_GETDLGCODE:
		return DLGC_WANTALLKEYS;

	case WM_NCHITTEST:
		return HTCLIENT;

	case WM_CLOSE:
		Dismiss();
		return 0;

	case WM_DESTROY:
		{
			HWND dying = hwnd;
			hwnd = NULL;
			if (GetCapture() == dying) {
				ReleaseCapture();
			}
		}
		return 0;

	default:
		return DefWindowProc(hwnd, message, wParam, lParam);
	}
}
