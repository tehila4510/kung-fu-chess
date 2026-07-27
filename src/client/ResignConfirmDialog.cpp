#include "client/ResignConfirmDialog.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace client {
namespace {

constexpr int kIdConfirm = 2101;
constexpr int kIdCancel = 2102;

struct DialogState {
    ResignConfirmDialogAction action = ResignConfirmDialogAction::Cancel;
};

LRESULT CALLBACK resignConfirmDialogProc(HWND hwnd, UINT msg, WPARAM wParam,
                                         LPARAM lParam) {
    DialogState* state =
        reinterpret_cast<DialogState*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_CREATE: {
            auto* create = reinterpret_cast<CREATESTRUCT*>(lParam);
            state = static_cast<DialogState*>(create->lpCreateParams);
            SetWindowLongPtr(hwnd, GWLP_USERDATA,
                             reinterpret_cast<LONG_PTR>(state));

            CreateWindowExA(
                0, "STATIC",
                "Are you sure? This will count as a loss.",
                WS_CHILD | WS_VISIBLE, 12, 20, 360, 40, hwnd, nullptr,
                create->hInstance, nullptr);
            CreateWindowExA(0, "BUTTON", "Resign",
                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                            100, 80, 100, 28, hwnd,
                            reinterpret_cast<HMENU>(
                                static_cast<INT_PTR>(kIdConfirm)),
                            create->hInstance, nullptr);
            CreateWindowExA(0, "BUTTON", "Cancel",
                            WS_CHILD | WS_VISIBLE | WS_TABSTOP, 220, 80, 100, 28,
                            hwnd,
                            reinterpret_cast<HMENU>(
                                static_cast<INT_PTR>(kIdCancel)),
                            create->hInstance, nullptr);
            return 0;
        }
        case WM_COMMAND: {
            if (state == nullptr) {
                break;
            }
            const int id = LOWORD(wParam);
            if (id == kIdConfirm) {
                state->action = ResignConfirmDialogAction::ConfirmResign;
                DestroyWindow(hwnd);
                return 0;
            }
            if (id == kIdCancel || id == IDCANCEL) {
                state->action = ResignConfirmDialogAction::Cancel;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            if (state != nullptr) {
                state->action = ResignConfirmDialogAction::Cancel;
            }
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

}  // namespace

ResignConfirmDialogAction showResignConfirmDialog() {
    DialogState state;

    WNDCLASSA wc{};
    wc.lpfnWndProc = resignConfirmDialogProc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "KungFuChessResignConfirmDialog";
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    if (RegisterClassA(&wc) == 0 &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return ResignConfirmDialogAction::Cancel;
    }

    const HWND hwnd = CreateWindowExA(
        WS_EX_DLGMODALFRAME, wc.lpszClassName, "Confirm Resign",
        WS_POPUP | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT, 400,
        160, nullptr, nullptr, wc.hInstance, &state);
    if (hwnd == nullptr) {
        return ResignConfirmDialogAction::Cancel;
    }

    RECT work{};
    SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0);
    RECT rc{};
    GetWindowRect(hwnd, &rc);
    const int width = rc.right - rc.left;
    const int height = rc.bottom - rc.top;
    const int x = work.left + ((work.right - work.left) - width) / 2;
    const int y = work.top + ((work.bottom - work.top) - height) / 2;
    SetWindowPos(hwnd, HWND_TOP, x, y, 0, 0, SWP_NOSIZE);

    ShowWindow(hwnd, SW_SHOW);
    EnableWindow(hwnd, TRUE);

    MSG msg;
    while (IsWindow(hwnd) && GetMessage(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessage(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
    }

    return state.action;
}

}  // namespace client
