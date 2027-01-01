// resource.h - resource IDs shared by app.rc and the code.

#ifndef RESOURCE_H
#define RESOURCE_H

#define IDI_APP 101

// Windows logos for the About tab (res\logos)
#define IDI_LOGO_XP     110
#define IDI_LOGO_VISTA  111
#define IDI_LOGO_7      112
#define IDI_LOGO_8_10   113

// Menu bar (shown while Alt / F10 menu mode is active)
#define IDR_MAINMENU    120
#define IDM_HELP_ABOUT  40001

// Help > About xSpec32 dialog
#define IDD_ABOUT          200
#define IDC_ABOUT_ICON     201
#define IDC_ABOUT_NAME     202
#define IDC_ABOUT_VERSION  203

// Install Queue > Options... dialog (one installer's arguments / stop-on-fail)
#define IDD_QUEUE_ITEM      210
#define IDC_QI_FILE         211
#define IDC_QI_ARGS         212
#define IDC_QI_STOPFAIL     213
#define IDC_QI_FORCE        214
#define IDC_QI_ADMIN        215

// Install Queue > Add INF... device picker
#define IDD_PICK_DEVICE     220
#define IDC_DP_TREE         221
#define IDC_DP_INF          222
#define IDC_DP_FOLDER       223

// Drivers tab > Match INF... results
#define IDD_INF_MATCH       230
#define IDC_IM_SUMMARY      231
#define IDC_IM_LIST         232
#define IDC_IM_INSTALL      233
#define IDC_IM_QUEUE        234

// Install Queue > Match INF... (tick the devices to add)
#define IDD_QUEUE_MATCH     250
#define IDC_QM_SUMMARY      251
#define IDC_QM_LIST         252
#define IDC_QM_ALL          253
#define IDC_QM_NONE         254

// Saved Devices > a device's note (editor)
#define IDD_NOTE           240
#define IDC_NOTE_TITLE_LBL 241
#define IDC_NOTE_TITLE     242
#define IDC_NOTE_TEXT      243
#define IDC_NOTE_FOLDER_LBL 244
#define IDC_NOTE_FOLDER    245

#endif
