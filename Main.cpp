#include "TrayIcon.h"
#include "AudioSession.h"

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
	TrayIcon trayIcon(hInstance);
	AudioManager audioManager;

	trayIcon.Create(); // Create system tray icon
	trayIcon.UpdateVolumeIcon(audioManager.GetVolume(), audioManager.GetMuted());

	audioManager.SetVolumeChangeCallback([&trayIcon](int volume, BOOL isMuted) {
		trayIcon.UpdateVolumeIcon(volume, isMuted);
		});

	MSG msg;
	while (GetMessage(&msg, NULL, 0, 0)) {
		TranslateMessage(&msg);
		DispatchMessage(&msg);
	}

	return msg.wParam;
}
