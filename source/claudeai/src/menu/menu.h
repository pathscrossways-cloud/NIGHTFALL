#pragma once

#include <D3D11.h>

class Menu
{
public:
	static bool Initialize(HWND hWnd, ID3D11Device* pDevice, ID3D11DeviceContext* pDeviceContext);
	static void Shutdown();

public:
	static void	DrawMenu();
	static void DrawSplash();
	static bool IsSplashActive();
	static void DrawWatermark();
	static void DrawKeybindList();
	static void DrawFpsCounter();
	static void HandlePanicKey();

public:
	inline static bool m_bMenuVisible = false;

private:
	inline static bool m_bInitialized = false;
};