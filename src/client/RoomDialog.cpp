#include "client/RoomDialog.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>

namespace client {
namespace {

constexpr int kIdEdit = 1001;
constexpr int kIdCreate = 1002;
constexpr int kIdJoin = 1003;
constexpr int kIdCancel = 1004;

struct DialogState {
    RoomDialogResult result;
    HWND edit = nullptr;
};

std::string readEditText(HWND edit) {
    if (edit == nullptr) {
        return {};
    }
    const int len = GetWindowTextLengthA(edit);
    if (len <= 0) {
        return {};
    }
    std::string text(static_cast<std::size_t>(len) + 1, '\0');
    GetWindowTextA(edit, text.data(), len + 1);
    text.resize(static_cast<std::size_t>(len));
    return text;
}

LRESULT CALLBACK roomDialogProc(HWND hwnd, UINT msg, WPARAM wParam,
                                LPARAM lParam) {
    DialogState* state =
        reinterpret_cast<DialogState*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_CREATE: {
            auto* create = reinterpret_cast<CREATESTRUCT*>(lParam);
            state = static_cast<DialogState*>(create->lpCreateParams);
            SetWindowLongPtr(hwnd, GWLP_USERDATA,
                             reinterpret_cast<LONG_PTR>(state));

            CreateWindowExA(0, "STATIC", "Room code (optional for Create):",
                            WS_CHILD | WS_VISIBLE, 12, 12, 300, 18, hwnd,
                            nullptr, create->hInstance, nullptr);
            state->edit =
                CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                12, 36, 300, 24, hwnd,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdEdit)),
                                create->hInstance, nullptr);
            CreateWindowExA(0, "BUTTON", "Create",
                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                            12, 76, 90, 28, hwnd,
                            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCreate)),
                            create->hInstance, nullptr);
            CreateWindowExA(0, "BUTTON", "Join",
                            WS_CHILD | WS_VISIBLE | WS_TABSTOP, 112, 76, 90, 28,
                            hwnd,
                            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdJoin)),
                            create->hInstance, nullptr);
            CreateWindowExA(0, "BUTTON", "Cancel",
                            WS_CHILD | WS_VISIBLE | WS_TABSTOP, 212, 76, 90, 28,
                            hwnd,
                            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCancel)),
                            create->hInstance, nullptr);
            if (state->edit != nullptr) {
                SetFocus(state->edit);
            }
            return 0;
        }
        case WM_COMMAND: {
            if (state == nullptr) {
                break;
            }
            const int id = LOWORD(wParam);
            if (id == kIdCreate) {
                state->result.action = RoomDialogAction::Create;
                state->result.code = readEditText(state->edit);
                DestroyWindow(hwnd);
                return 0;
            }
            if (id == kIdJoin) {
                state->result.action = RoomDialogAction::Join;
                state->result.code = readEditText(state->edit);
                DestroyWindow(hwnd);
                return 0;
            }
            if (id == kIdCancel || id == IDCANCEL) {
                state->result.action = RoomDialogAction::Cancel;
                state->result.code.clear();
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            if (state != nullptr) {
                state->result.action = RoomDialogAction::Cancel;
                state->result.code.clear();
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

RoomDialogResult showRoomDialog() {
    DialogState state;

    WNDCLASSA wc{};
    wc.lpfnWndProc = roomDialogProc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "KungFuChessRoomDialog";
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    if (RegisterClassA(&wc) == 0 &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return state.result;
    }

    const HWND hwnd = CreateWindowExA(
        WS_EX_DLGMODALFRAME, wc.lpszClassName, "Room",
        WS_POPUP | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT, 340,
        160, nullptr, nullptr, wc.hInstance, &state);
    if (hwnd == nullptr) {
        return state.result;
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

    return state.result;
}

}  // namespace client
