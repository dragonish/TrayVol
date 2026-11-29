#ifndef MENUWINDOW_H
#define MENUWINDOW_H

#include <vector>
#include <string>
#include <windows.h>

// One entry of the menu. An id of 0 makes the entry a separator, and a caption
// is a label that cannot be picked.
struct MenuItem
{
	UINT id;
	std::wstring glyph;   // Segoe Fluent Icons / Segoe MDL2 Assets character
	std::wstring text;
	bool caption;
	bool enabled;
	bool checkable;
	bool checked;

	MenuItem();
	MenuItem(UINT id, std::wstring glyph, std::wstring text, bool caption = false);
};

// A popup menu painted by the application instead of by the system. Shell menus
// on Windows 11 use rounded corners, roomier rows and the Segoe UI Variable
// family; TrackPopupMenu still draws a square Windows 7 style menu with the
// system font and no dark mode, which is why this exists.
class MenuWindow
{
public:
	MenuWindow();
	~MenuWindow();

	// Shows the menu with its bottom edge at anchor and blocks until an entry is
	// picked, the menu is dismissed, or the application is switched away from.
	// Returns the chosen id, or 0 when nothing was picked.
	UINT Show(HWND owner, std::vector<MenuItem> items, POINT anchor);

private:
	HWND hwnd;
	UINT chosen;
	int hot;
	bool closing;
	bool highContrast;
	UINT dpi;
	int width;
	int height;

	int paddingX;        // left inset of the icon column
	int paddingY;        // top and bottom inset of the whole menu
	int highlightInset;  // inset of the hover highlight from the window edge
	int rowHeight;
	int iconSize;
	int iconGap;         // space between the icon column and the text
	int separatorHeight;
	int separatorInset;
	int cornerRadius;

	COLORREF background;
	COLORREF border;
	COLORREF text;
	COLORREF caption;
	COLORREF hover;
	COLORREF hotText;
	COLORREF separator;
	COLORREF accent;

	HFONT fontText;
	HFONT fontCaption;
	HFONT fontGlyph;

	std::vector<MenuItem> items;
	std::vector<RECT> rows;

	int Scale(int value) const;
	void Prepare();
	void BuildRows();
	void Place(POINT anchor);
	void ApplyWindowChrome();
	void Paint(HDC hdc);
	void PaintRow(HDC hdc, int index);
	int HitTest(POINT pt) const;
	void SetHot(int index);
	void MoveHot(int delta);
	void SelectEdge(bool first);
	void ActivateHot();
	void Dismiss();

	static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
	LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
};

#endif // MENUWINDOW_H
