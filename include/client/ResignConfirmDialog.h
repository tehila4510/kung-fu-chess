#ifndef CLIENT_RESIGN_CONFIRM_DIALOG_H
#define CLIENT_RESIGN_CONFIRM_DIALOG_H

namespace client {

enum class ResignConfirmDialogAction {
    Cancel,
    ConfirmResign
};

ResignConfirmDialogAction showResignConfirmDialog();

}  // namespace client

#endif
