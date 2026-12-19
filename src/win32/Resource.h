/**
 * @file Resource.h
 * @brief Ids of the dialog resources in res/LogViewer.rc.
 *
 * Also read by the resource compiler: only \#define, no C++ constructs.
 */

#pragma once

#define IDI_LOGVIEWER          1

#define IDD_ABOUT              101
#define IDD_UPDATE             102
#define IDD_EDITOR             103

// About
#define IDC_ABOUT_VERSION      1000
#define IDC_ABOUT_COMMIT       1001
#define IDC_ABOUT_COPY         1002
#define IDC_ABOUT_DIRTY        1003
#define IDC_ABOUT_BUILT        1004
#define IDC_ABOUT_UPDATES      1005
#define IDC_ABOUT_SHORTCUTS    1007

// Updates
#define IDC_UPDATE_SOURCE      1018
#define IDC_UPDATE_RUNNING     1019
#define IDC_UPDATE_STATUS      1020
#define IDC_UPDATE_CHECK       1021
#define IDC_UPDATE_INSTALL     1022
#define IDC_UPDATE_PAGE        1023
#define IDC_UPDATE_AUTOMATIC   1024

// Editor
#define IDC_EDITOR_PRESET      1030
#define IDC_EDITOR_COMMAND     1031
#define IDC_EDITOR_BROWSE      1032
#define IDC_EDITOR_EFFECTIVE   1033
#define IDC_EDITOR_INTRO       1034

#ifndef IDC_STATIC
#define IDC_STATIC             (-1)
#endif
