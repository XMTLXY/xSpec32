// sw_resource.h - resource and command IDs of the Software tab (res\software.rc and src\sw\).
// Kept apart from src\resource.h: several control names here (IDC_LIST, ...) are also used
// as local names in the other panels.
#pragma once

#define IDR_SW_ACCEL        102
#define IDR_CACERT          103

#define IDD_ENTRY           300
#define IDD_BUILD           301
#define IDD_CATEGORIES      302
#define IDD_INPUT           303
#define IDD_CHOOSE          304
#define IDD_OPTIONS         305

// Options dialog
#define IDC_O_FOLDER        1501
#define IDC_O_BROWSE        1502
#define IDC_O_RESET         1503
#define IDC_O_TARGET        1504
#define IDC_O_ONLYCOMPAT    1505
#define IDC_O_INSECURE      1506
#define IDC_O_ASKVER        1507

// Version chooser dialog
#define IDC_CH_PROMPT       1401
#define IDC_CH_LIST         1402
#define IDC_CH_REMEMBER     1404
#define IDC_CH_SKIP         1405

// Software (entry) dialog
#define IDC_E_NAME          1001
#define IDC_E_CATEGORY      1002
#define IDC_E_DESC          1003
#define IDC_E_BUILDS        1004
#define IDC_E_ADDBUILD      1005
#define IDC_E_EDITBUILD     1006
#define IDC_E_REMOVEBUILD   1007
#define IDC_E_UP            1008
#define IDC_E_DOWN          1009
#define IDC_E_WEBSITE       1010
#define IDC_E_OPENWEB       1011
#define IDC_E_NOTES         1012
#define IDC_E_STEP          1013

// Download (build) dialog
#define IDC_B_URLS          1101
#define IDC_B_FILENAME      1102
#define IDC_B_FROMURL       1103
#define IDC_B_VERSION       1104
#define IDC_B_LABEL         1105
#define IDC_B_OS0           1110
#define IDC_B_OS1           1111
#define IDC_B_OS2           1112
#define IDC_B_OS3           1113
#define IDC_B_OS4           1114
#define IDC_B_OS5           1115
#define IDC_B_OS6           1116
#define IDC_B_X86           1120
#define IDC_B_X64           1121
#define IDC_B_SIZE          1122
#define IDC_B_SHA           1123
#define IDC_B_HASHFILE      1124
#define IDC_B_SILENT        1125
#define IDC_B_PAGEURL       1127
#define IDC_B_OPENPAGE      1128

// Categories dialog
#define IDC_C_LIST          1201
#define IDC_C_ADD           1202
#define IDC_C_RENAME        1203
#define IDC_C_DELETE        1204
#define IDC_C_UP            1205
#define IDC_C_DOWN          1206

// Input dialog
#define IDC_I_PROMPT        1301
#define IDC_I_EDIT          1302

// Software tab controls
#define IDC_SEARCH          2001
#define IDC_TARGET          2002
#define IDC_LIST            2004
#define IDC_DLLIST          2005
#define IDC_STATUSBAR       2006
#define IDC_FOLDER          2007
#define IDC_LBL_SEARCH      2008
#define IDC_LBL_TARGET      2009
#define IDC_LBL_FOLDER      2010
#define IDC_VIEW            2011
#define IDC_LBL_VIEW        2012
#define IDC_DEVICE          2013
#define IDC_LBL_DEVICE      2014

// Commands (buttons, context menus and keyboard shortcuts share these)
#define ID_FILE_SAVE        45003
#define ID_IMPORT     45006
#define ID_ENTRY_ADD        45010
#define ID_ENTRY_EDIT       45011
#define ID_ENTRY_REMOVE     45012
#define ID_CATEGORIES       45013
#define ID_CHECK_ALL        45014
#define ID_UNCHECK_ALL      45015
#define ID_CHECK_CAT        45016
#define ID_UNCHECK_CAT      45017
#define ID_FOCUS_SEARCH     45018
#define ID_OPEN_WEBSITE     45019
#define ID_DOWNLOAD         45020
#define ID_DL_PAUSE         45021
#define ID_DL_RESUME        45022
#define ID_DL_CANCEL        45023
#define ID_DL_CLEAR         45025
#define ID_DL_ACCEPT        45026
#define ID_DL_SHOW          45027
#define ID_OPEN_DLPAGE      45028
#define ID_FOLDER_CHANGE    45030
#define ID_FOLDER_OPEN      45031
#define ID_INSTALL          45040
#define ID_OPTIONS          45060
#define ID_ORDER_ADD        45070
#define ID_ORDER_UP         45072
#define ID_ORDER_DOWN       45073
