#ifndef TRAYICON_H
#define TRAYICON_H

#include <vector>
#include <string>
#include <windows.h>
#include <shellapi.h>
#include "MenuWindow.h"
#include "StartupRegistry.h"

class TrayIcon
{
public: 
	TrayIcon(HINSTANCE hInstance);
	~TrayIcon();
	void Create();
	void UpdateVolumeIcon(int volume, BOOL isMuted);
	void ShowContextMenu();
	void ChangeStartup();

private:
	HWND hwnd;
	NOTIFYICONDATA nid;
	MenuWindow menu;
	HICON hCurrentIcon;
	StartupRegistry* sr;

	int lastVolume;      // remembered so the icon can be redrawn after a theme change
	BOOL lastMuted;
	bool darkTaskbar;    // cached TaskbarIsDark() result, refreshed on theme messages

	HICON CreateIconWithText(int volume, BOOL isMuted);
	void RefreshForTheme();
	static bool TaskbarIsDark();
	static DWORD ReadDword(const wchar_t* subKey, const wchar_t* value, DWORD fallback);
	static LRESULT CALLBACK WindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lPAram);
	std::wstring GetVersionString();
};

#endif // TRAYICON_H
