#ifndef RENDERER_H
#define RENDERER_H

#include "view/Img.h"

#include <string>
#include <vector>

namespace view {

// The Img pointed to must outlive this PlacedSprite. Do not store PlacedSprite
// beyond the frame it was created for (e.g. rebuild each render tick).
struct PlacedSprite {
    const Img* image = nullptr;
    int x = 0;
    int y = 0;
};

enum class HighlightKind {
    Move,
    Capture,
    LongRest,
    ShortRest
};

struct CellOverlay {
    int center_x = 0;
    int center_y = 0;
    int radius = 0;
    // Used by rest cooldown overlays (cell rectangle + remaining fraction).
    int cell_x = 0;
    int cell_y = 0;
    int cell_w = 0;
    int cell_h = 0;
    double remaining = 0.0;
    HighlightKind kind = HighlightKind::Move;
};

// Optional side-panel move history. panel_width <= 0 disables the HUD.
struct HistoryHud {
    std::vector<std::string> white_lines;
    std::vector<std::string> black_lines;
    int white_score = 0;
    int black_score = 0;
    // Empty name → color + SCORE only (lobby / offline).
    std::string white_name;
    int white_elo = 0;
    std::string black_name;
    int black_elo = 0;
    int panel_width = 0;
    int board_width = 0;
};

// Optional lobby buttons + status line drawn by Renderer (OpenCV only).
struct UiChrome {
    bool show_play_button = false;
    int play_x = 0;
    int play_y = 0;
    int play_w = 0;
    int play_h = 0;
    bool show_room_button = false;
    int room_x = 0;
    int room_y = 0;
    int room_w = 0;
    int room_h = 0;
    bool show_leave_button = false;
    int leave_x = 0;
    int leave_y = 0;
    int leave_w = 0;
    int leave_h = 0;
    std::string status_line;
};

class Renderer {
public:
    Renderer(Img background, std::string window_name);
    int showFrame(const std::vector<PlacedSprite>& sprites,
                  const std::vector<CellOverlay>& overlays, int wait_ms,
                  const std::string& banner_text = "",
                  const HistoryHud& history = HistoryHud{},
                  const UiChrome& ui = UiChrome{}) const;

    bool isOpen() const;

    void close() const;

private:
    Img background_;
    std::string window_name_;
};

}  // namespace view

#endif
