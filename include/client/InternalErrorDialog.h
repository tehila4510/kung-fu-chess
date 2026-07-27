#ifndef CLIENT_INTERNAL_ERROR_DIALOG_H
#define CLIENT_INTERNAL_ERROR_DIALOG_H

namespace client {

enum class InternalErrorDialogAction {
    TryAgain,
    Disconnect
};

InternalErrorDialogAction showInternalErrorDialog(bool wasSeated, int matchId);

}  // namespace client

#endif
