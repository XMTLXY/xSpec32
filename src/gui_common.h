// gui_common.h - fonts, control creation and the shared "specs" list view.

#ifndef GUI_COMMON_H
#define GUI_COMMON_H

#include <windows.h>
#include "app.h"

extern HINSTANCE g_hInst;
extern HFONT g_font;
extern HFONT g_fontBold;

void Gui_InitFonts();
void Gui_FreeFonts();

// Creates a child control with the UI font; position it later with MoveWindow.
HWND Gui_Create(const wchar_t* cls, const wchar_t* text, DWORD style, DWORD exStyle, HWND parent, int id);
std::wstring Gui_GetText(HWND h);
int Gui_Message(HWND owner, const std::wstring& text, UINT flags);

// Two-column Property/Value list. Section headings are drawn bold.
HWND SpecList_Create(HWND parent, int id);
void SpecList_Fill(HWND lv, const DeviceInfo& d, bool withFileInfo);
void SpecList_Message(HWND lv, const std::wstring& msg);
void SpecList_FitColumns(HWND lv);
LRESULT SpecList_CustomDraw(LPARAM lParam);   // forward NM_CUSTOMDRAW here

#endif
