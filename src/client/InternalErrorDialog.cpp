#include "client/InternalErrorDialog.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>

namespace client {
namespace {

constexpr int kIdTryAgain = 2001;
constexpr int kIdDisconnect = 2002;

struct DialogState {
    InternalErrorDialogAction action = InternalErrorDialogAction::TryAgain;
    bool wasSeated = false;
    int matchId = -1;
};

std::string buildBody(bool wasSeated, int matchId) {
    std::string body =
        "A server-side error occurred while handling your request.\n\n";
    if (wasSeated) {
        body += "Your local board may be out of sync with the match";
        if (matchId >= 0) {
            body += " (match " + std::to_string(matchId) + ")";
        }
        body += ".\n\n";
    }
    body += "Try Again continues without resending the last command.\n"
            "Disconnect closes the connection and returns to the lobby.";
    return body;
}

LRESULT CALLBACK internalErrorDialogProc(HWND hwnd, UINT msg, WPARAM wParam,
                                         LPARAM lParam) {
    DialogState* state =
        reinterpret_cast<DialogState*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_CREATE: {
            auto* create = reinterpret_cast<CREATESTRUCT*>(lParam);
            state = static_cast<DialogState*>(create->lpCreateParams);
            SetWindowLongPtr(hwnd, GWLP_USERDATA,
                             reinterpret_cast<LONG_PTR>(state));

            const std::string body =
                buildBody(state->wasSeated, state->matchId);
            CreateWindowExA(0, "STATIC", body.c_str(),
                            WS_CHILD | WS_VISIBLE, 12, 12, 400, 120, hwnd,
                            nullptr, create->hInstance, nullptr);
            CreateWindowExA(0, "BUTTON", "Try Again",
                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                            120, 150, 100, 28, hwnd,
                            reinterpret_cast<HMENU>(
                                static_cast<INT_PTR>(kIdTryAgain)),
                            create->hInstance, nullptr);
            CreateWindowExA(0, "BUTTON", "Disconnect",
                            WS_CHILD | WS_VISIBLE | WS_TABSTOP, 240, 150, 100,
                            28, hwnd,
                            reinterpret_cast<HMENU>(
                                static_cast<INT_PTR>(kIdDisconnect)),
                            create->hInstance, nullptr);
            return 0;
        }
        case WM_COMMAND: {
            if (state == nullptr) {
                break;
            }
            const int id = LOWORD(wParam);
            if (id == kIdTryAgain) {
                state->action = InternalErrorDialogAction::TryAgain;
                DestroyWindow(hwnd);
                return 0;
            }
            if (id == kIdDisconnect) {
                state->action = InternalErrorDialogAction::Disconnect;
                DestroyWindow(hwnd);
                return 0;
            }
            if (id == IDCANCEL) {
                state->action = InternalErrorDialogAction::TryAgain;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            if (state != nullptr) {
                state->action = InternalErrorDialogAction::TryAgain;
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

InternalErrorDialogAction showInternalErrorDialog(bool wasSeated, int matchId) {
    DialogState state;
    state.wasSeated = wasSeated;
    state.matchId = matchId;

    WNDCLASSA wc{};
    wc.lpfnWndProc = internalErrorDialogProc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "KungFuChessInternalErrorDialog";
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    if (RegisterClassA(&wc) == 0 &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return InternalErrorDialogAction::TryAgain;
    }

    const HWND hwnd = CreateWindowExA(
        WS_EX_DLGMODALFRAME, wc.lpszClassName, "Server Error",
        WS_POPUP | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT, 440,
        230, nullptr, nullptr, wc.hInstance, &state);
    if (hwnd == nullptr) {
        return InternalErrorDialogAction::TryAgain;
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
