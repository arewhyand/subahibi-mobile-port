/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * window.c - the Win32 back end's main window (inc/bgi/os.h): its
 *            creation, the display mode, GDI presentation, and the cursor
 *            and keyboard state
 *
 * This is the original's windowing code (window creation, the display mode
 * part of its mode switch, the DC blit of its presentation) with the
 * engine's decisions removed: wherever the original called into the
 * interpreter, this back end raises the matching OsEventHandlers_t
 * callback (wndproc.c) and the engine (src/sys/window.c) does what the
 * original did there.  The child windows are in child.c, the EDIT control
 * in edit.c, the debugger's window in dbgwin.c.
 *
 * Differences from the original, all deliberate:
 *   * The classes are registered and the windows created through the
 *     wide-character calls, so the windows are Unicode windows: the title
 *     is converted from the engine's Shift-JIS (wide.c) and shows the same
 *     on every system.
 *   * The display mode is switched with ChangeDisplaySettings instead of
 *     IDirectDraw::SetDisplayMode (the original creates a DirectDraw object
 *     only for the mode switch, GetScanLine and GetMonitorFrequency; the
 *     vertical-blank emulation that used the last two is not reproduced).
 *   * The back buffer is plain memory, so presenting uses StretchDIBits
 *     where the original selected its DIB section into a memory DC and
 *     called BitBlt.  The pixels copied are the same.
 *   * The icon (0x65) and the cursor (0x6A) are resources of the original
 *     executable.  They are loaded when a resource script provides them and
 *     silently absent otherwise (LoadIcon / LoadCursor return NULL and the
 *     class falls back to no icon / the arrow).
 */
#include "win32_internal.h"
#include "bgi/engine.h"
#include "bgi/mobile_viewport.h"
#include "bgi/gfx.h"
#include "bgi/gfx/reading.h"
#include "bgi/gfx/scene_edges.h"
#include "bgi/gfx/portrait_panel.h"
#include "bgi/gfx/hud_layout.h"
#include "bgi/sys.h"

#include <stdlib.h>
#include <wchar.h>

HWND gWin32MainWnd;               // the main window; NULL before OS_WindowCreate and after WM_DESTROY
OsEventHandlers_t gWin32Handlers; // the engine's callbacks, copied by OS_SetEventHandlers
static int gClassesRegistered;    // RegisterClasses has run (the classes outlive the window)

// the frame the window manager adds around the 800x600 client area (pixels, both sides together)
int gWin32FrameW, gWin32FrameH;

// the cursor table and the shape "80 67" selected (wndproc.c applies it on WM_SETCURSOR)
HCURSOR gWin32Cursors[5];
int gWin32CursorShape;

// the display mode: 1 while ChangeDisplaySettings is in effect
static int gModeChanged;
static int gPreviewWidth, gPreviewHeight, gPreviewPictureWidth, gPreviewPictureHeight;
static int gPreviewLeft, gPreviewTop, gPreviewRight, gPreviewBottom;
static WCHAR gPreviewWindowClass[64] = WIN32_PREVIEW_WINDOW_CLASS;
static WCHAR gPreviewMutexName[64] = L"OpenBGI Mobile Preview instance";
static ReadingLayout_t gPreviewReading;
static uint32_t gPreviewChapter;

static void InvalidPreviewOption(const char* option)
{
	fprintf(stderr, "Invalid Windows preview option %s.\n", option);
	exit(EXIT_FAILURE);
}

static void LoadPreviewOptions(void)
{
	const char* size = getenv("BGI_MOBILE_PREVIEW");
	const char* insets = getenv("BGI_MOBILE_PREVIEW_INSETS");
	const char* instance = getenv("BGI_MOBILE_PREVIEW_INSTANCE");
	char tail;
	if(!size && !insets && !instance)
		return;
	if(!size || sscanf(size, "%4dx%4d%c", &gPreviewWidth, &gPreviewHeight, &tail) != 2 ||
		gPreviewWidth < 200 || gPreviewWidth > 4096 || gPreviewHeight < 200 || gPreviewHeight > 4096)
		InvalidPreviewOption("BGI_MOBILE_PREVIEW");
	if(insets && (sscanf(insets, "%4d,%4d,%4d,%4d%c", &gPreviewLeft, &gPreviewTop, &gPreviewRight, &gPreviewBottom, &tail) != 4 ||
		gPreviewLeft < 0 || gPreviewTop < 0 || gPreviewRight < 0 || gPreviewBottom < 0 ||
		gPreviewLeft + gPreviewRight >= gPreviewWidth || gPreviewTop + gPreviewBottom >= gPreviewHeight))
		InvalidPreviewOption("BGI_MOBILE_PREVIEW_INSETS");
	if(instance)
	{
		if(strspn(instance, "0123456789abcdef") != 16 || instance[16])
			InvalidPreviewOption("BGI_MOBILE_PREVIEW_INSTANCE");
		WCHAR suffix[17];
		Win32_ToWide(instance, suffix, 17);
		swprintf(gPreviewWindowClass, BGI_COUNTOF(gPreviewWindowClass), L"%ls %ls", WIN32_PREVIEW_WINDOW_CLASS, suffix);
		swprintf(gPreviewMutexName, BGI_COUNTOF(gPreviewMutexName), L"OpenBGI Mobile Preview instance %ls", suffix);
	}
}

int Win32_PreviewActive(void)
{
	static int loaded;
	if(!loaded)
	{
		loaded = 1;
		LoadPreviewOptions();
	}
	return gPreviewWidth > 0;
}

const WCHAR* Win32_PreviewClass(void)
{
	return gPreviewWindowClass;
}

const WCHAR* Win32_PreviewMutexName(void)
{
	return gPreviewMutexName;
}

void Win32_PreviewResetLayout(void)
{
	gPreviewReading = (ReadingLayout_t){0};
	gPreviewChapter = 0;
}

static int PreviewScale(int value, int clientSize, int logicalSize)
{
	return (int)((int64_t)value * clientSize / logicalSize);
}

static MobileViewport_t PreviewSafeRegion(const RECT* client)
{
	MobileViewport_t region = {0, 0, client->right, client->bottom};
	MobileViewport_t safe = MobileViewport_Inset(region,
		PreviewScale(gPreviewLeft, region.width, gPreviewWidth), PreviewScale(gPreviewTop, region.height, gPreviewHeight),
		PreviewScale(gPreviewRight, region.width, gPreviewWidth), PreviewScale(gPreviewBottom, region.height, gPreviewHeight));
	return MobileViewport_CenterLandscape(region, safe);
}

static MobileViewport_t PreviewFit(HWND hwnd)
{
	RECT client = {0, 0, 0, 0};
	if(gPreviewReading.picture.width)
		return gPreviewReading.picture;
	GetClientRect(hwnd, &client);
	return MobileViewport_Fit(gPreviewPictureWidth, gPreviewPictureHeight, PreviewSafeRegion(&client));
}

int Win32_PreviewPoint(HWND hwnd, int* x, int* y)
{
	if(!Win32_PreviewActive())
		return 1;
	if(PortraitPanel_IsHudEditor(gPreviewChapter) || PortraitPanel_IsSettings(gPreviewChapter) ||
		PortraitPanel_IsKeyConfig(gPreviewChapter) ||
		PortraitPanel_IsActionMenu(gPreviewChapter) ||
		PortraitPanel_IsConfirmation(gPreviewChapter) || PortraitPanel_IsMusic(gPreviewChapter) ||
		PortraitPanel_IsSave(gPreviewChapter))
		return 0;
	MobileViewport_t source = gPreviewReading.source;
	if(!gPreviewChapter && source.width &&
		MobileViewport_PicturePoint(gPreviewReading.panel, source.width, source.height, x, y))
	{
		*x += source.x;
		*y += source.y;
		Reading_DialoguePoint(source, x, y);
		if(Reading_DockMenuHit(*x, *y))
		{
			*x = gPreviewPictureWidth / 2;
			*y = gPreviewPictureHeight / 2;
		}
		else if(HudLayout_Source(source))
			Reading_LandscapeDockPoint(x, y);
		return 1;
	}
	if(!gPreviewChapter && source.height == gPreviewPictureHeight && source.width)
	{
		*x = *y = -1;
		return 1;
	}
	if(MobileViewport_PicturePoint(PreviewFit(hwnd), gPreviewPictureWidth, gPreviewPictureHeight, x, y))
		return 1;
	if(!gPreviewChapter && ActionMenu_NativeGameplay())
	{
		*x = *y = -1;
		return 1;
	}
	return 0;
}

int Win32_PreviewChapterTap(int x, int y)
{
	if(!gPreviewChapter || !MobileViewport_PicturePoint(gPreviewReading.panel, 65536, 65536, &x, &y))
		return 0;
	PortraitPanel_Tap(gPreviewChapter, x, y);
	return 1;
}

int Win32_PreviewDockMenu(int x, int y)
{
	MobileViewport_t source = gPreviewReading.source;
	if(gPreviewChapter || !Reading_DockMenuVisible(source) ||
		!MobileViewport_PicturePoint(gPreviewReading.panel, source.width, source.height, &x, &y))
		return 0;
	x += source.x;
	y += source.y;
	Reading_DialoguePoint(source, &x, &y);
	return Reading_DockMenuHit(x, y);
}

int Win32_PreviewConfigScroll(int delta)
{
	return PortraitPanel_IsHudEditor(gPreviewChapter) || SavePanel_Wheel(gPreviewChapter, delta / WHEEL_DELTA) ||
		ExtrasPanel_Wheel(gPreviewChapter, delta) ||
		SettingsPanel_Scroll(gPreviewChapter, delta * 64);
}

int Win32_PreviewConfigPointer(int phase, int x, int y)
{
	MobileViewport_t panel = gPreviewReading.panel;
	if((!PortraitPanel_IsSettings(gPreviewChapter) && !PortraitPanel_IsLandscapeSettings(gPreviewChapter) &&
		!PortraitPanel_IsCoverTitle(gPreviewChapter) && !PortraitPanel_IsHudEditor(gPreviewChapter) && !PortraitPanel_IsConfirmation(gPreviewChapter) &&
		!PortraitPanel_IsSaveGrid(gPreviewChapter) && !PortraitPanel_IsBacklog(gPreviewChapter) && !PortraitPanel_IsRouteChoice(gPreviewChapter) &&
		!PortraitPanel_IsExtras(gPreviewChapter) && !PortraitPanel_IsChapterMap(gPreviewChapter)) ||
		!panel.width || !panel.height)
		return 0;
	if(phase == CONFIG_POINTER_HOVER && !PortraitPanel_IsCoverTitle(gPreviewChapter) &&
		!PortraitPanel_IsConfirmation(gPreviewChapter) && !PortraitPanel_IsSaveGrid(gPreviewChapter) &&
		!PortraitPanel_IsBacklog(gPreviewChapter) && !PortraitPanel_IsRouteChoice(gPreviewChapter) && !PortraitPanel_IsExtras(gPreviewChapter) && !PortraitPanel_IsChapterMap(gPreviewChapter))
		return 0;
	x = (int)((int64_t)(x - panel.x) * 65536 / panel.width);
	y = (int)((int64_t)(y - panel.y) * 65536 / panel.height);
	if(phase == CONFIG_POINTER_DOWN && ((unsigned)x >= 65536 || (unsigned)y >= 65536))
		return 0;
	int handled = PortraitPanel_Pointer(gPreviewChapter, phase, x, y);
	return handled || PortraitPanel_IsHudEditor(gPreviewChapter);
}

uint32_t Win32_PreviewDecisionAt(int x, int y, int* answer)
{
	int route = PortraitPanel_IsRouteChoice(gPreviewChapter);
	if(!route && !PortraitPanel_IsConfirmation(gPreviewChapter))
		return 0;
	*answer = -1;
	if(MobileViewport_PicturePoint(gPreviewReading.panel, 65536, 65536, &x, &y))
		*answer = route ? RouteChoice_Button(gPreviewChapter, x, y) : ConfirmationPanel_Button(gPreviewChapter, x, y);
	return gPreviewChapter;
}

static void PreviewWindowSize(RECT* outer)
{
	RECT work = {0, 0, 0, 0};
	MobileViewport_t region, fitted;
	SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
	region = (MobileViewport_t){work.left + 24, work.top + 40, work.right - work.left - 48,
		work.bottom - work.top - 88};
	if(region.width <= 0 || region.height <= 0)
		region = (MobileViewport_t){0, 0, 960, 720};
	if(gPreviewWidth <= region.width && gPreviewHeight <= region.height)
	{
		region.x += (region.width - gPreviewWidth) / 2;
		region.y += (region.height - gPreviewHeight) / 2;
		region.width = gPreviewWidth;
		region.height = gPreviewHeight;
	}
	fitted = MobileViewport_Fit(gPreviewWidth, gPreviewHeight, region);
	*outer = (RECT){fitted.x, fitted.y, fitted.x + fitted.width, fitted.y + fitted.height};
	AdjustWindowRectEx(outer, WS_OVERLAPPEDWINDOW, FALSE, 0);
}

void Win32_PreviewCapture(HWND hwnd)
{
	static const WCHAR request[] = L".preview-capture.request";
	static const WCHAR staging[] = L".preview-capture.partial";
	static const WCHAR result[] = L".preview-capture.bmp";
	RECT client;
	BITMAPINFO info = {0};
	BITMAPFILEHEADER header = {0};
	HDC dc;
	HBITMAP texture;
	HGDIOBJ old;
	void* pixels;
	FILE* output;
	int ok;
	if(GetFileAttributesW(request) == INVALID_FILE_ATTRIBUTES || !DeleteFileW(request))
		return;
	if(!GetClientRect(hwnd, &client) || client.right <= 0 || client.bottom <= 0)
		return;
	info.bmiHeader.biSize = sizeof info.bmiHeader;
	info.bmiHeader.biWidth = client.right;
	info.bmiHeader.biHeight = -client.bottom;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biSizeImage = (DWORD)(client.right * client.bottom * 4);
	dc = CreateCompatibleDC(NULL);
	if(!dc)
		return;
	texture = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, NULL, 0);
	if(texture)
	{
		old = SelectObject(dc, texture);
		SendMessageW(hwnd, WM_PRINTCLIENT, (WPARAM)dc, PRF_CLIENT);
		GdiFlush();
		header.bfType = 0x4d42;
		header.bfOffBits = sizeof header + sizeof info.bmiHeader;
		header.bfSize = header.bfOffBits + info.bmiHeader.biSizeImage;
		output = _wfopen(staging, L"wb");
		if(output)
		{
			ok = fwrite(&header, sizeof header, 1, output) == 1
				&& fwrite(&info.bmiHeader, sizeof info.bmiHeader, 1, output) == 1
				&& fwrite(pixels, info.bmiHeader.biSizeImage, 1, output) == 1;
			if(fclose(output) == 0 && ok)
				MoveFileExW(staging, result, MOVEFILE_REPLACE_EXISTING);
		}
		SelectObject(dc, old);
		DeleteObject(texture);
	}
	DeleteDC(dc);
}

// ---- window creation ---------------------------------------------------------------------------

void OS_SetEventHandlers(const OsEventHandlers_t* h)
{
	gWin32Handlers = *h;
}

// the fixed frame of a WS_CAPTION pop-up: twice the fixed border in width, the caption plus twice the border in height; also stored for OS_WindowCreate
void OS_FrameMetrics(int* fw, int* fh)
{
	gWin32FrameW = GetSystemMetrics(SM_CXFIXEDFRAME) * 2;
	gWin32FrameH = GetSystemMetrics(SM_CYCAPTION) + GetSystemMetrics(SM_CYFIXEDFRAME) * 2;
	*fw = gWin32FrameW;
	*fh = gWin32FrameH;
}

int OS_FrameTop(void) // the caption and the top border
{
	return GetSystemMetrics(SM_CYCAPTION) + GetSystemMetrics(SM_CYFIXEDFRAME);
}

void OS_ScreenSize(int* w, int* h)
{
	*w = GetSystemMetrics(SM_CXSCREEN);
	*h = GetSystemMetrics(SM_CYSCREEN);
}

/* The two window classes of the original (BGI_MAIN_CLASS with its icon
 * and the arrow cursor, BGI_CHILD_CLASS sharing them) and the cursor
 * table; done once, 1 when both classes exist, 0 when one cannot be
 * registered. */
static int RegisterClasses(void)
{
	WNDCLASSEXW wc;
	if(gClassesRegistered)
		return 1;
	memset(&wc, 0, sizeof wc);
	wc.cbSize = sizeof wc;
	wc.style = CS_OWNDC | CS_DBLCLKS;
	wc.lpfnWndProc = Win32_MainWndProc;
	wc.hInstance = gWin32Instance;
	wc.hIcon = LoadIconW(gWin32Instance, MAKEINTRESOURCEW(0x65));
	wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
	wc.hbrBackground = NULL;
	wc.lpszClassName = Win32_PreviewActive() ? Win32_PreviewClass() : BGI_MAIN_CLASS;
	if(!RegisterClassExW(&wc))
		return 0;

	// CS_OWNDC | CS_NOCLOSE | CS_SAVEBITS | CS_BYTEALIGNCLIENT | CS_BYTEALIGNWINDOW
	wc.style = 0x3020;
	wc.lpfnWndProc = Win32_ChildWndProc;
	wc.lpszClassName = BGI_CHILD_CLASS;
	if(!RegisterClassExW(&wc))
		return 0;

	// the cursor table; entries 2..4 stay NULL
	gWin32Cursors[0] = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
	gWin32Cursors[1] = LoadCursorW(gWin32Instance, MAKEINTRESOURCEW(0x6a));
	gWin32CursorShape = 0;
	gClassesRegistered = 1;
	return 1;
}

/* The main window, hidden, with the frame of OS_FrameMetrics added around
 * the client size and the title as OsCommon_MainTitle spells it; the EDIT
 * control is created with it.  `created` is raised from inside
 * CreateWindowEx (WM_CREATE).  0 when a class or the window cannot be
 * created. */
int OS_WindowCreate(const OsWindowDesc_t* d)
{
	HWND hwnd;
	char title[0x400];
	WCHAR wide[0x400];
	if(!RegisterClasses())
		return 0;
	OsCommon_MainTitle(title, sizeof title, d->title);
	Win32_ToWide(title, wide, (int)BGI_COUNTOF(wide));
	// WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, created hidden
	if(Win32_PreviewActive())
	{
		RECT outer;
		PreviewWindowSize(&outer);
		gPreviewPictureWidth = d->width;
		gPreviewPictureHeight = d->height;
		hwnd = CreateWindowExW(0, Win32_PreviewClass(), wide, WS_OVERLAPPEDWINDOW,
			outer.left, outer.top, outer.right - outer.left, outer.bottom - outer.top,
			NULL, NULL, gWin32Instance, NULL);
	}
	else
		hwnd = CreateWindowExW(0, BGI_MAIN_CLASS, wide, 0x80ca0000, d->x, d->y,
			d->width + gWin32FrameW, d->height + gWin32FrameH, NULL, NULL, gWin32Instance, NULL);
	if(!hwnd)
		return 0;
	gWin32MainWnd = hwnd;
	if(Win32_PreviewActive())
		SetTimer(hwnd, WIN32_PREVIEW_CAPTURE_TIMER, 250, NULL);

	Win32Edit_Create(hwnd);
	return 1;
}

void OS_WindowDestroy(void)
{
	if(gWin32MainWnd)
		DestroyWindow(gWin32MainWnd); // WM_DESTROY clears gWin32MainWnd
}

int OS_WindowAlive(void)
{
	return gWin32MainWnd != NULL && IsWindow(gWin32MainWnd);
}

// "80 64": show (SW_SHOWNORMAL, paint at once, and a frame refresh so the style set before showing takes) or hide
void OS_WindowShow(int show)
{
	if(!gWin32MainWnd)
		return;
	if(show)
	{
		ShowWindow(gWin32MainWnd, SW_SHOWNORMAL);
		UpdateWindow(gWin32MainWnd);
		SetWindowPos(gWin32MainWnd, NULL, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_FRAMECHANGED);
	}
	else
	{
		ShowWindow(gWin32MainWnd, SW_HIDE);
	}
}

// "80 66": the title as OsCommon_MainTitle spells it (NULL clears the game's part)
void OS_WindowSetTitle(const char* t)
{
	char title[0x400];
	WCHAR wide[0x400];
	if(!gWin32MainWnd)
		return;
	OsCommon_MainTitle(title, sizeof title, t);
	Win32_ToWide(title, wide, (int)BGI_COUNTOF(wide));
	SetWindowTextW(gWin32MainWnd, wide);
}

// move the outer origin without resizing or re-ordering; the engine re-centres the window with it after WM_DISPLAYCHANGE
void OS_WindowMove(int x, int y)
{
	if(gWin32MainWnd && !Win32_PreviewActive())
		SetWindowPos(gWin32MainWnd, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
}

// GetWindowRect: the outer rectangle in screen pixels; all zero without a window
void OS_WindowGetRect(int* x, int* y, int* w, int* h)
{
	RECT r = {0, 0, 0, 0};
	if(gWin32MainWnd)
		GetWindowRect(gWin32MainWnd, &r);
	*x = r.left;
	*y = r.top;
	*w = r.right - r.left;
	*h = r.bottom - r.top;
}

int OS_WindowMinimized(void)
{
	return gWin32MainWnd ? IsIconic(gWin32MainWnd) != 0 : 0;
}

int OS_WindowActive(void) // 1 when the main window is the foreground window
{
	return gWin32MainWnd && GetForegroundWindow() == gWin32MainWnd;
}

void OS_WindowMinimize(void) // "80 65": CloseWindow, which minimises despite its name
{
	if(gWin32MainWnd)
		CloseWindow(gWin32MainWnd);
}

void OS_WindowClose(void) // SendMessage(WM_CLOSE), as Alt+F4 does; `close_request` is raised from inside the call
{
	if(gWin32MainWnd)
		SendMessageW(gWin32MainWnd, WM_CLOSE, 0, 0);
}

/* The status window of the main window's default IME window: closed (0)
 * before the interpreter runs and opened (1) again afterwards
 * (src/sys/engine.c brackets the run with the two calls, as WinMain does
 * in the original).  Posted, so it takes effect on a later pump. */
void OS_ImeStatus(int open)
{
	HWND ime;
	if(!gWin32MainWnd)
		return;
	ime = ImmGetDefaultIMEWnd(gWin32MainWnd);
	if(ime)
		PostMessageW(ime, WM_IME_CONTROL, open ? IMC_OPENSTATUSWINDOW : IMC_CLOSESTATUSWINDOW, 0);
}

// ---- display mode ------------------------------------------------------------------------------

/* ChangeDisplaySettings(CDS_FULLSCREEN) to w x h at bpp bits when
 * `fullscreen` is set, the desktop mode again otherwise (always 1).  0
 * when the mode is refused; the engine then tries the next depth and
 * falls back to windowed mode when every depth fails, as the original did
 * with IDirectDraw::SetDisplayMode. */
int OS_DisplaySetMode(int fullscreen, int w, int h, int bpp)
{
	DEVMODEW dm;
	if(Win32_PreviewActive())
		return !fullscreen;
	if(!fullscreen)
	{
		OS_DisplayRestore();
		return 1;
	}
	memset(&dm, 0, sizeof dm);
	dm.dmSize = sizeof dm;
	dm.dmPelsWidth = (DWORD)w;
	dm.dmPelsHeight = (DWORD)h;
	dm.dmBitsPerPel = (DWORD)bpp;
	dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
	if(ChangeDisplaySettingsW(&dm, CDS_FULLSCREEN) != DISP_CHANGE_SUCCESSFUL)
		return 0;
	gModeChanged = 1;
	return 1;
}

void OS_DisplayRestore(void) // back to the desktop mode (ChangeDisplaySettings(NULL, 0)) when a mode switch is in effect
{
	if(gModeChanged)
		ChangeDisplaySettingsW(NULL, 0);
	gModeChanged = 0;
}

// a borderless WS_POPUP window covering the mode from (0, 0)
void OS_WindowSetFullscreen(int modeW, int modeH)
{
	if(!gWin32MainWnd)
		return;
	SetWindowLongW(gWin32MainWnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
	SetWindowPos(gWin32MainWnd, NULL, 0, 0, modeW, modeH, SWP_FRAMECHANGED);
}

// the framed window again at the outer origin (x, y), sized for the client area
void OS_WindowSetWindowed(int x, int y, int clientW, int clientH)
{
	if(!gWin32MainWnd)
		return;
	if(Win32_PreviewActive())
	{
		gPreviewPictureWidth = clientW;
		gPreviewPictureHeight = clientH;
		InvalidateRect(gWin32MainWnd, NULL, FALSE);
		return;
	}
	// WS_VISIBLE | WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX
	SetWindowLongW(gWin32MainWnd, GWL_STYLE, 0x90ca0000);
	SetWindowPos(gWin32MainWnd, NULL, x, y, clientW + gWin32FrameW, clientH + gWin32FrameH, SWP_FRAMECHANGED);
}

// ---- presentation ------------------------------------------------------------------------------

OsDc_t* OS_WindowGetDc(void)
{
	return gWin32MainWnd ? (OsDc_t*)GetDC(gWin32MainWnd) : NULL;
}

void OS_WindowReleaseDc(OsDc_t* dc)
{
	if(dc && gWin32MainWnd)
		ReleaseDC(gWin32MainWnd, (HDC)dc);
}

/* A BITMAPINFOHEADER for `rows` rows of a surface as the original builds
 * one: top-down (negative height), BI_RGB at the surface depth,
 * so a 16-bit surface is RGB 5-5-5 and a 32-bit one 0x00RRGGBB.  biWidth
 * is taken from the pitch so any 4-byte padding is honoured. */
void Win32_SurfaceHeader(BITMAPINFOHEADER* bi, const OsSurface_t* s, int rows)
{
	int bytesPP = s->bpp / 8;
	memset(bi, 0, sizeof *bi);
	bi->biSize = sizeof *bi;
	bi->biWidth = bytesPP ? s->pitch / bytesPP : s->width;
	bi->biHeight = -rows;
	bi->biPlanes = 1;
	bi->biBitCount = (WORD)s->bpp;
	bi->biCompression = BI_RGB;
	bi->biSizeImage = (DWORD)(s->pitch * rows);
}

static void PreviewReadingBitmap(HDC dc, const Bmp_t* bitmap, MobileViewport_t dest)
{
	OsSurface_t surface = {0};
	BITMAPINFOHEADER info;
	surface.pixels = bitmap->pixels;
	surface.pitch = bitmap->pitch;
	surface.width = bitmap->w;
	surface.height = bitmap->h;
	surface.bpp = ModeBits(bitmap->mode);
	Win32_SurfaceHeader(&info, &surface, surface.height);
	StretchDIBits(dc, dest.x, dest.y, dest.width, dest.height, 0, 0, surface.width, surface.height,
		surface.pixels, (const BITMAPINFO*)&info, DIB_RGB_COLORS, SRCCOPY);
}

static void PreviewDialogueBitmap(HDC dc, const Bmp_t* panel, MobileViewport_t dest)
{
	BITMAPINFO info = {0};
	info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	info.bmiHeader.biWidth = panel->w;
	info.bmiHeader.biHeight = -panel->h;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	void* pixels;
	HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, NULL, 0);
	if(!bitmap)
		return;
	HDC layer = CreateCompatibleDC(dc);
	if(layer)
	{
		for(int y = 0; y < panel->h; ++y)
		{
			const uint32_t* from = (const uint32_t*)(panel->pixels + (size_t)y * panel->pitch);
			uint32_t* to = (uint32_t*)pixels + (size_t)y * panel->w;
			for(int x = 0; x < panel->w; ++x)
			{
				unsigned alpha = from[x] >> 24, pixel = alpha << 24;
				for(int shift = 0; shift < 24; shift += 8)
					pixel |= (((from[x] >> shift & 255u) * alpha + 127) / 255) << shift;
				to[x] = pixel;
			}
		}
		HGDIOBJ previous = SelectObject(layer, bitmap);
		GdiAlphaBlend(dc, dest.x, dest.y, dest.width, dest.height, layer, 0, 0, panel->w, panel->h,
			(BLENDFUNCTION){AC_SRC_OVER, 0, 255, AC_SRC_ALPHA});
		SelectObject(layer, previous);
		DeleteDC(layer);
	}
	DeleteObject(bitmap);
}

static uint32_t PreviewIntroPixel(const Bmp_t* image, int x, int y)
{
	const uint8_t* row = image->pixels + (size_t)y * image->pitch;
	if(image->bpp == 4)
		return ((const uint32_t*)row)[x];
	if(image->bpp == 2)
	{
		uint32_t pixel = ((const uint16_t*)row)[x];
		uint32_t r = (pixel >> 10) & 31, g = (pixel >> 5) & 31, b = pixel & 31;
		return ((r << 3 | r >> 2) << 16) | ((g << 3 | g >> 2) << 8) | (b << 3 | b >> 2);
	}
	return 0;
}

static int PreviewReadingFrame(HDC dc)
{
	const Bmp_t* panel;
	const Bmp_t* art;
	DispObj_t* window;
	uint32_t serial, chapter;
	RECT client;
	ReadingLayout_t layout;
	MobileViewport_t source = {0};
	int saved, fits;
	if(gMoviePlaying || !GetClientRect(gWin32MainWnd, &client))
		return 0;
	MobileViewport_t output = {0, 0, client.right, client.bottom};
	MobileViewport_t region = PreviewSafeRegion(&client);
	if(StartupIntro_Active() && gGfx && gGfx->back.pixels && (saved = SaveDC(dc)))
	{
		const Bmp_t* art = &gGfx->back;
		int x = art->w / 16, y = art->h / 16, right = art->w - x - 1, bottom = art->h - y - 1;
		uint32_t matte = StartupIntro_Matte(PreviewIntroPixel(art, x, y), PreviewIntroPixel(art, right, y),
			PreviewIntroPixel(art, x, bottom), PreviewIntroPixel(art, right, bottom));
		const Bmp_t plate = {(uint8_t*)&matte, 4, 1, 1, PM_RGB32, 4};
		PreviewReadingBitmap(dc, &plate, output);
		SetStretchBltMode(dc, HALFTONE);
		MobileViewport_t source[9], destination[9];
		int pieces = MobileViewport_StartupPieces(art->w, art->h, output,
			MobileViewport_Fit(art->w, art->h, region), source, destination);
		for(int i = 0; i < pieces; ++i)
		{
			MobileViewport_t src = source[i];
			Bmp_t strip = *art;
			Bmp_Crop(&strip, &(Rect_t){src.x, src.y, src.x + src.width - 1, src.y + src.height - 1});
			PreviewReadingBitmap(dc, &strip, destination[i]);
		}
		RestoreDC(dc, saved);
		Win32_PreviewResetLayout();
		return 1;
	}
	int gap = PreviewScale(12, client.right, gPreviewWidth);
	PortraitPanel_Viewport(output, region, gap);
	panel = Reading_Panel(&serial, &window, &chapter, &source);
	if(!panel)
	{
		if((!gMobileReading && !gMobileJapanese) || !gGfx)
			return 0;
		art = &gGfx->back;
		MobileViewport_t picture = Reading_StoryPicture(region, art->w, art->h, gap);
		int story = picture.width > 0;
		if(!story)
			picture = MobileViewport_Fit(art->w, art->h, region);
		int pause = ActionMenu_NativeGameplay();
		const Bmp_t* backdrop = pause ? Reading_NativeBackdrop(output, picture) : NULL;
		const Bmp_t* scene = Reading_NativeSceneArtwork();
		if(!pause)
			backdrop = scene ? Reading_SceneBackdrop(scene, output, picture) : Reading_NativeBackdrop(output, picture);
		if((!backdrop && !story) || !(saved = SaveDC(dc)))
			return 0;
		SetStretchBltMode(dc, HALFTONE);
		if(backdrop)
			PreviewReadingBitmap(dc, backdrop, output);
		else
			FillRect(dc, &client, (HBRUSH)GetStockObject(BLACK_BRUSH));
		if(scene)
			art = Reading_FeatherLandscapeEdges(scene, backdrop, output, picture);
		PreviewReadingBitmap(dc, art, picture);
		RestoreDC(dc, saved);
		Win32_PreviewResetLayout();
		gPreviewReading.picture = picture;
		return 1;
	}
	int route = PortraitPanel_IsRouteChoice(chapter);
	if(client.right >= client.bottom && !route && !PortraitPanel_IsConfirmation(chapter) && !PortraitPanel_IsOrientation(chapter) &&
		!PortraitPanel_IsHudEditor(chapter) && !PortraitPanel_IsLandscapeFullBleed(chapter) && !HudLayout_Source(source))
		return 0;
	if(PortraitPanel_IsSettings(chapter) || PortraitPanel_IsCoverTitle(chapter) ||
		PortraitPanel_IsSaveGrid(chapter) || PortraitPanel_IsComposedConfirmation(chapter) ||
		PortraitPanel_IsBacklog(chapter) ||
		PortraitPanel_IsHudEditor(chapter) || PortraitPanel_IsLandscapeFullBleed(chapter))
		region = output;
	// Reserve the phone's Controls space when comparing the reading composition.
	fits = HudLayout_Source(source) ? HudLayout_GameLayout(&layout, region, source, gap) :
		route ? RouteChoice_Layout(&layout, region, gPreviewPictureWidth, gPreviewPictureHeight,
			panel->w, panel->h, 0, 0, gap) :
		chapter ? PortraitPanel_Layout(&layout, chapter, region, gPreviewPictureWidth, gPreviewPictureHeight,
		panel->w, panel->h, gap) :
		Reading_AuthoredLayout(&layout, region, gPreviewPictureWidth, gPreviewPictureHeight, panel->w, panel->h, gap);
	if(!fits)
		return 0;
	if((!chapter || PortraitPanel_IsStandaloneConfirmation(chapter)) && !HudLayout_Source(source))
	{
		MobileViewport_t story = Reading_StoryPicture(region, gPreviewPictureWidth, gPreviewPictureHeight, gap);
		if(story.width)
			layout.picture = story;
	}
	art = Reading_Artwork(window);
	int scene = !chapter || route || PortraitPanel_IsStandaloneConfirmation(chapter);
	if(scene)
		art = Reading_SceneArtwork(art);
	if(!art || !(saved = SaveDC(dc)))
		return 0;
	FillRect(dc, &client, (HBRUSH)GetStockObject(BLACK_BRUSH));
	SetStretchBltMode(dc, HALFTONE);
	SetBrushOrgEx(dc, 0, 0, NULL);
	const Bmp_t* backdrop = scene ? Reading_SceneBackdrop(art, output, layout.picture) : NULL;
	if(PortraitPanel_IsOrientation(chapter) && !PortraitPanel_IsLandscapeFullBleed(chapter))
		backdrop = Reading_SceneBackdrop(SettingsPanel_LandscapeBackdropArt(), output, layout.panel);
	if(backdrop)
		PreviewReadingBitmap(dc, backdrop, (MobileViewport_t){0, 0, client.right, client.bottom});
	if(scene)
		art = Reading_FeatherLandscapeEdges(art, backdrop, output, layout.picture);
	if(layout.picture.width)
		PreviewReadingBitmap(dc, art, layout.picture);
	if(source.width)
	{
		PreviewDialogueBitmap(dc, panel, layout.panel);
		if(!HudLayout_Source(source) && source.height == gPreviewPictureHeight && layout.panel.y > 0)
		{
			Bmp_t edge = *panel;
			const Rect_t row = {0, 0, panel->w - 1, 0};
			Bmp_Crop(&edge, &row);
			PreviewDialogueBitmap(dc, &edge,
				(MobileViewport_t){layout.panel.x, 0, layout.panel.width, layout.panel.y});
		}
		int lower = layout.panel.y + layout.panel.height;
		if(!HudLayout_Source(source) && lower < client.bottom)
		{
			Bmp_t edge = *panel;
			const Rect_t row = {0, panel->h - 1, panel->w - 1, panel->h - 1};
			Bmp_Crop(&edge, &row);
			PreviewDialogueBitmap(dc, &edge,
				(MobileViewport_t){layout.panel.x, lower, layout.panel.width, client.bottom - lower});
		}
	}
	else if(PortraitPanel_IsConfirmation(chapter) || route)
		PreviewDialogueBitmap(dc, panel, layout.panel);
	else if(chapter)
		PreviewReadingBitmap(dc, panel, layout.panel);
	else
		layout.panel = (MobileViewport_t){0};
	RestoreDC(dc, saved);
	layout.source = source;
	gPreviewReading = layout;
	gPreviewChapter = chapter;
	return 1;
}

static void PreviewBlit(HDC dc, int dstX, int dstY, int w, int h, const OsSurface_t* src, int srcX, int srcY)
{
	BITMAPINFOHEADER info;
	MobileViewport_t fit;
	int left, top, right, bottom, x, y, saved;
	if(PreviewReadingFrame(dc))
		return;
	if(gPreviewReading.panel.width)
	{
		RECT client;
		Win32_PreviewResetLayout();
		if(GetClientRect(gWin32MainWnd, &client))
			FillRect(dc, &client, (HBRUSH)GetStockObject(BLACK_BRUSH));
		dstX = dstY = srcX = srcY = 0;
		w = src->width;
		h = src->height;
	}
	fit = PreviewFit(gWin32MainWnd);
	if(fit.width <= 0 || fit.height <= 0)
		return;
	left = fit.x + dstX * fit.width / gPreviewPictureWidth;
	top = fit.y + dstY * fit.height / gPreviewPictureHeight;
	right = fit.x + (dstX + w) * fit.width / gPreviewPictureWidth;
	bottom = fit.y + (dstY + h) * fit.height / gPreviewPictureHeight;
	x = fit.x + (dstX - srcX) * fit.width / gPreviewPictureWidth;
	y = fit.y + (dstY - srcY) * fit.height / gPreviewPictureHeight;
	saved = SaveDC(dc);
	if(!saved)
		return;
	IntersectClipRect(dc, fit.x, fit.y, fit.x + fit.width, fit.y + fit.height);
	IntersectClipRect(dc, left - 1, top - 1, right + 1, bottom + 1);
	/* The default GDI reduction mode combines bits instead of averaging
	 * colors. Sample the full picture so dirty rectangles share one filter grid. */
	SetStretchBltMode(dc, HALFTONE);
	SetBrushOrgEx(dc, 0, 0, NULL);
	Win32_SurfaceHeader(&info, src, src->height);
	StretchDIBits(dc, x, y, src->width * fit.width / gPreviewPictureWidth,
		src->height * fit.height / gPreviewPictureHeight, 0, 0, src->width, src->height,
		src->pixels, (const BITMAPINFO*)&info, DIB_RGB_COLORS, SRCCOPY);
	RestoreDC(dc, saved);
}

/* w x h pixels of the surface from (srcX, srcY) to (dstX, dstY) of the
 * window, unscaled: the original's BitBlt from its memory DC, done here
 * as a 1:1 StretchDIBits.  `dc` NULL takes and releases the main
 * window's own; nothing happens without a window, an empty rectangle or
 * a surface without pixels. */
void OS_BlitToWindow(OsDc_t* dc, int dstX, int dstY, int w, int h, const OsSurface_t* src, int srcX, int srcY)
{
	BITMAPINFOHEADER bi;
	HDC hdc = (HDC)dc;
	int own = 0;
	const uint8_t* bits;
	if(w <= 0 || h <= 0 || !src->pixels)
		return;
	if(!hdc)
	{
		if(!gWin32MainWnd)
			return;
		hdc = GetDC(gWin32MainWnd);
		own = 1;
	}
	if(Win32_PreviewActive() && gWin32MainWnd)
		PreviewBlit(hdc, dstX, dstY, w, h, src, srcX, srcY);
	else
	{
		/* Point the DIB at the first source row so ySrc stays zero. */
		bits = (const uint8_t*)src->pixels + (size_t)srcY * (size_t)src->pitch;
		Win32_SurfaceHeader(&bi, src, h);
		StretchDIBits(hdc, dstX, dstY, w, h, srcX, 0, w, h, bits, (const BITMAPINFO*)&bi, DIB_RGB_COLORS, SRCCOPY);
	}
	if(own)
		ReleaseDC(gWin32MainWnd, hdc);
}

/* The whole surface stretched to dstW x dstH at (dstX, dstY).  With `clip`
 * ({left, top, right, bottom}, right / bottom exclusive) the output is
 * clipped to that rectangle and filtered (HALFTONE), and the context is
 * put back as it was; without one the context is used as it is.  `dc`
 * NULL takes the main window's own. */
void OS_StretchToWindow(OsDc_t* dc, int dstX, int dstY, int dstW, int dstH, const OsSurface_t* src, const int* clip)
{
	BITMAPINFOHEADER bi;
	HDC hdc = (HDC)dc;
	HRGN rgn = NULL;
	POINT oldOrg = {0, 0};
	int oldMode = 0, own = 0;
	if(!src->pixels || dstW <= 0 || dstH <= 0)
		return;
	if(!hdc)
	{
		if(!gWin32MainWnd)
			return;
		hdc = GetDC(gWin32MainWnd);
		own = 1;
	}
	Win32_SurfaceHeader(&bi, src, src->height);
	if(clip)
	{
		rgn = CreateRectRgn(clip[0], clip[1], clip[2], clip[3]);
		SelectClipRgn(hdc, rgn);
		oldMode = SetStretchBltMode(hdc, HALFTONE);
		SetBrushOrgEx(hdc, 0, 0, &oldOrg); // HALFTONE needs the brush origin re-asserted
	}
	StretchDIBits(hdc, dstX, dstY, dstW, dstH, 0, 0, src->width, src->height, src->pixels,
		(const BITMAPINFO*)&bi, DIB_RGB_COLORS, SRCCOPY);
	if(clip)
	{
		SetStretchBltMode(hdc, oldMode);
		SetBrushOrgEx(hdc, oldOrg.x, oldOrg.y, NULL);
		SelectClipRgn(hdc, NULL);
		DeleteObject(rgn);
	}
	if(own)
		ReleaseDC(gWin32MainWnd, hdc);
}

void OS_WindowFillBlack(void) // the whole client area black: the `paint` handler's answer while there is no picture yet
{
	RECT rc;
	HDC hdc;
	if(!gWin32MainWnd)
		return;
	GetClientRect(gWin32MainWnd, &rc);
	hdc = GetDC(gWin32MainWnd);
	FillRect(hdc, &rc, (HBRUSH)GetStockObject(BLACK_BRUSH));
	ReleaseDC(gWin32MainWnd, hdc);
}

// ---- cursor and keyboard state -----------------------------------------------------------------

// "80 67": remember the shape (0..4; anything else is the arrow); WM_SETCURSOR applies it
void OS_CursorSetShape(int shape)
{
	gWin32CursorShape = (shape >= 0 && shape < 5) ? shape : 0;
}

// ShowCursor(TRUE / FALSE): the system counts the calls; src/sys/cursor.c keeps its own shown flag and calls this when it flips (and again after a mode switch, which resets the count)
void OS_CursorShow(int show)
{
	ShowCursor(show != 0);
}

void OS_CursorGetPos(int* x, int* y)
{
	POINT p;
	GetCursorPos(&p);
	if(Win32_PreviewActive() && gWin32MainWnd)
	{
		int x, y;
		ScreenToClient(gWin32MainWnd, &p);
		x = p.x;
		y = p.y;
		if(!Win32_PreviewPoint(gWin32MainWnd, &x, &y))
			x = y = -1;
		p = (POINT){x, y};
		ClientToScreen(gWin32MainWnd, &p);
	}
	*x = p.x;
	*y = p.y;
}

void OS_CursorSetPos(int x, int y)
{
	if(Win32_PreviewActive() && gWin32MainWnd)
	{
		MobileViewport_t fit = PreviewFit(gWin32MainWnd);
		POINT point = {x, y};
		ScreenToClient(gWin32MainWnd, &point);
		point.x = fit.x + point.x * fit.width / gPreviewPictureWidth;
		point.y = fit.y + point.y * fit.height / gPreviewPictureHeight;
		ClientToScreen(gWin32MainWnd, &point);
		x = point.x;
		y = point.y;
	}
	SetCursorPos(x, y);
}

void OS_ScreenToClient(int* x, int* y) // unchanged without a window
{
	POINT p;
	p.x = *x;
	p.y = *y;
	if(gWin32MainWnd)
		ScreenToClient(gWin32MainWnd, &p);
	*x = p.x;
	*y = p.y;
}

void OS_ClientToScreen(int* x, int* y) // unchanged without a window
{
	POINT p;
	p.x = *x;
	p.y = *y;
	if(gWin32MainWnd)
		ClientToScreen(gWin32MainWnd, &p);
	*x = p.x;
	*y = p.y;
}

int OS_MouseButtonsSwapped(void) // GetSystemMetrics(SM_SWAPBUTTON): the user swapped the left and right buttons
{
	return GetSystemMetrics(SM_SWAPBUTTON) != 0;
}

int OS_KeyState(int vk) // GetAsyncKeyState: the key is down now
{
	return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

void OS_KeyboardState(uint8_t out[256])
{
	GetKeyboardState(out);
}
