#include "client/ClientApplication.h"

#include "bus/GameEvent.h"
#include "client/RoomDialog.h"
#include "realtime/MotionView.h"
#include "realtime/RestView.h"
#include "util/Env.h"
#include "util/Logger.h"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>

namespace {

int requirePositiveCellExtent(int image_extent, int grid_count, const char* axis) {
    if (grid_count <= 0) {
        throw std::runtime_error(std::string("Board layout has invalid ") + axis +
                                 " count.");
    }
    const int cell = image_extent / grid_count;
    if (cell <= 0) {
        throw std::runtime_error("Board image is too small for the layout grid.");
    }
    return cell;
}

std::string engineTokenToAsset(const std::string& engine_token) {
    if (engine_token.empty() || engine_token == ".") {
        return "";
    }
    if (engine_token.size() != 2) {
        return engine_token;
    }

    const char color = engine_token[0];
    const char kind = engine_token[1];
    const char color_letter = (color == 'w') ? 'W' : 'B';
    return std::string(1, kind) + std::string(1, color_letter);
}

view::PlacedSprite placeSprite(const view::Img& sprite, double row, double col,
                               int cell_w, int cell_h, int origin_x) {
    const int x =
        origin_x + static_cast<int>(col * cell_w) + (cell_w - sprite.width()) / 2;
    const int y = static_cast<int>(row * cell_h) + (cell_h - sprite.height()) / 2;
    return view::PlacedSprite{&sprite, x, y};
}

bool isExitKey(int key) {
    return key == 27 || key == 'q' || key == 'Q';
}

const std::string& motionState(const MotionView& motion) {
    static const std::string jump = graphics::kJumpState;
    static const std::string move = graphics::kMoveState;
    return (motion.from == motion.to) ? jump : move;
}

const std::string& restState(RestKind kind) {
    static const std::string short_rest = graphics::kShortRestState;
    static const std::string long_rest = graphics::kLongRestState;
    return kind == RestKind::Short ? short_rest : long_rest;
}

std::map<Position, const RestView*> indexRests(const std::vector<RestView>& rests) {
    std::map<Position, const RestView*> by_cell;
    for (const RestView& rest : rests) {
        by_cell[rest.at] = &rest;
    }
    return by_cell;
}

view::Img makeWindowBackground(view::Img board, int panel_w) {
    if (!board.is_loaded()) {
        throw std::runtime_error("Board background image must be loaded.");
    }
    if (panel_w <= 0) {
        throw std::invalid_argument("History panel width must be positive.");
    }
    view::Img canvas;
    canvas.create(board.width() + 2 * panel_w, board.height());
    board.draw_on(canvas, panel_w, 0);
    return canvas;
}

std::vector<std::string> formatHistoryLines(
    const std::vector<MoveHistoryEntry>& entries) {
    std::vector<std::string> lines;
    lines.reserve(entries.size());
    for (const MoveHistoryEntry& entry : entries) {
        lines.push_back(MoveHistorySubscriber::formatEntry(entry));
    }
    return lines;
}

}  // namespace

const std::string client::ClientApplication::kWindowName = "Kung Fu Chess";

client::ClientApplication::ClientApplication(graphics::BoardLayout layout,
                                             view::Img background,
                                             graphics::IFrameStateSource& frameSource,
                                             IMatchmaker& matchmaker,
                                             graphics::IBoardInput& boardInput,
                                             graphics::IFrameSideEffects& sideEffects,
                                             EventBus* bus, Logger* logger)
    : layout_(std::move(layout)),
      cell_w_(requirePositiveCellExtent(background.width(), layout_.cols, "column")),
      cell_h_(requirePositiveCellExtent(background.height(), layout_.rows, "row")),
      cell_size_{cell_w_, cell_h_},
      board_w_(background.width()),
      panel_w_(kPanelWidth),
      play_btn_x_((kPanelWidth - kPlayButtonW) / 2),
      play_btn_y_(background.height() - kPlayButtonH - 24),
      room_btn_x_((kPanelWidth - kRoomButtonW) / 2),
      room_btn_y_(background.height() - kPlayButtonH - kRoomButtonH - 36),
      leave_btn_x_((kPanelWidth - kLeaveButtonW) / 2),
      leave_btn_y_(background.height() - kLeaveButtonH - 24),
      frameSource_(frameSource),
      matchmaker_(matchmaker),
      boardInput_(boardInput),
      sideEffects_(sideEffects),
      bus_(bus),
      logger_(logger),
      mapper_(cell_w_, cell_h_, layout_.cols, layout_.rows, kPanelWidth, 0),
      cache_(),
      visuals_(),
      renderer_(makeWindowBackground(std::move(background), kPanelWidth), kWindowName),
      sound_(envOr("SOUNDS_DIR", "assets/sounds"),
             logger != nullptr ? logger->tee("Sound") : std::cout),
      history_() {
    if (bus_ != nullptr) {
        bus_->subscribe(&sound_);
        bus_->subscribe(&history_);
        GameEvent started;
        started.type = GameEventType::GameStarted;
        publish(started);
    }
}

client::ClientApplication::~ClientApplication() {
    if (bus_ != nullptr) {
        bus_->unsubscribe(&history_);
        bus_->unsubscribe(&sound_);
    }
}

void client::ClientApplication::publish(const GameEvent& event) {
    if (bus_ == nullptr) {
        return;
    }
    GameEvent stamped = event;
    stamped.timeMs = sideEffects_.elapsedMs();
    bus_->publish(stamped);
}

std::string client::ClientApplication::pieceAt(const Position& at) const {
    const GameSnapshot snap = frameSource_.getSnapshot();
    if (at.row < 0 || at.col < 0 ||
        at.row >= static_cast<int>(snap.cells.size()) ||
        at.col >= static_cast<int>(snap.cells[static_cast<size_t>(at.row)].size())) {
        return ".";
    }
    return snap.cells[static_cast<size_t>(at.row)][static_cast<size_t>(at.col)];
}

bool client::ClientApplication::hitPlayButton(int x, int y) const {
    return matchmaker_.isPlayVisible() && x >= play_btn_x_ &&
           x < play_btn_x_ + kPlayButtonW && y >= play_btn_y_ &&
           y < play_btn_y_ + kPlayButtonH;
}

bool client::ClientApplication::hitRoomButton(int x, int y) const {
    return matchmaker_.isRoomEntryVisible() && x >= room_btn_x_ &&
           x < room_btn_x_ + kRoomButtonW && y >= room_btn_y_ &&
           y < room_btn_y_ + kRoomButtonH;
}

bool client::ClientApplication::hitLeaveButton(int x, int y) const {
    return matchmaker_.isLeaveRoomVisible() && x >= leave_btn_x_ &&
           x < leave_btn_x_ + kLeaveButtonW && y >= leave_btn_y_ &&
           y < leave_btn_y_ + kLeaveButtonH;
}

void client::ClientApplication::openRoomDialog() {
    const RoomDialogResult result = showRoomDialog();
    if (result.action == RoomDialogAction::Cancel) {
        return;
    }
    if (result.action == RoomDialogAction::Create) {
        matchmaker_.requestCreateRoom(result.code);
        if (logger_ != nullptr) {
            logger_->log(LogLevel::Info, "UI", "Create room requested.");
        } else {
            std::cout << "Create room requested.\n";
        }
        return;
    }
    if (result.action == RoomDialogAction::Join) {
        matchmaker_.requestJoinRoom(result.code);
        if (logger_ != nullptr) {
            logger_->log(LogLevel::Info, "UI", "Join room requested.");
        } else {
            std::cout << "Join room requested.\n";
        }
    }
}

int client::ClientApplication::run() {
    auto uiLog = [this](const std::string& message) {
        if (logger_ != nullptr) {
            logger_->log(LogLevel::Info, "UI", message);
        } else {
            std::cout << message << '\n';
        }
    };
    uiLog("Press ESC or Q (or close the window) to exit.");
    if (matchmaker_.isPlayVisible()) {
        uiLog("Click Play to matchmake, or Room to create/join a private room.");
    } else {
        uiLog("Click a piece to select it, then click a destination to move.");
        uiLog("Double-click a piece to jump in place.");
    }

    auto previous_time = std::chrono::steady_clock::now();

    while (true) {
        const auto now_time = std::chrono::steady_clock::now();
        const double dt_seconds =
            std::chrono::duration<double>(now_time - previous_time).count();
        previous_time = now_time;

        const int dt_ms =
            static_cast<int>(std::min(dt_seconds * 1000.0,
                                      static_cast<double>(kMaxFrameStepMs)));
        if (dt_ms > 0) {
            const GameSnapshot before = sideEffects_.captureBeforeAdvance();
            frameSource_.advance(dt_ms);
            sideEffects_.onAfterAdvance(before);
        } else {
            frameSource_.advance(0);
        }
        matchmaker_.processPendingDialogs();

        const std::vector<view::PlacedSprite> sprites = buildSprites(dt_seconds);
        const GameSnapshot snapshot = frameSource_.getSnapshot();
        const std::vector<MotionView> motions = frameSource_.activeMotions();
        const std::vector<RestView> rests = frameSource_.activeRests();
        std::vector<view::CellOverlay> overlays = buildRestOverlays(rests);
        const std::vector<view::CellOverlay> legal =
            buildLegalMoveOverlays(snapshot, motions);
        overlays.insert(overlays.end(), legal.begin(), legal.end());

        std::string banner = matchmaker_.bannerText();
        if (banner.empty() && (snapshot.gameOver || frameSource_.isGameOver())) {
            banner = "GAME OVER";
        }

        view::HistoryHud history_hud;
        history_hud.panel_width = panel_w_;
        history_hud.board_width = board_w_;
        history_hud.white_score = history_.whiteScore();
        history_hud.black_score = history_.blackScore();
        history_hud.white_lines = formatHistoryLines(history_.whiteEntries());
        history_hud.black_lines = formatHistoryLines(history_.blackEntries());
        history_hud.white_name = matchmaker_.whiteSeatName();
        history_hud.white_elo = matchmaker_.whiteSeatRating();
        history_hud.black_name = matchmaker_.blackSeatName();
        history_hud.black_elo = matchmaker_.blackSeatRating();

        view::UiChrome ui;
        ui.show_play_button = matchmaker_.isPlayVisible();
        ui.play_x = play_btn_x_;
        ui.play_y = play_btn_y_;
        ui.play_w = kPlayButtonW;
        ui.play_h = kPlayButtonH;
        ui.show_room_button = matchmaker_.isRoomEntryVisible();
        ui.room_x = room_btn_x_;
        ui.room_y = room_btn_y_;
        ui.room_w = kRoomButtonW;
        ui.room_h = kRoomButtonH;
        ui.show_leave_button = matchmaker_.isLeaveRoomVisible();
        ui.leave_x = leave_btn_x_;
        ui.leave_y = leave_btn_y_;
        ui.leave_w = kLeaveButtonW;
        ui.leave_h = kLeaveButtonH;
        ui.status_line = matchmaker_.statusLine();

        const int key = renderer_.showFrame(sprites, overlays, kFrameWaitMs, banner,
                                            history_hud, ui);

        handleMouseClick(view::Img::pollMouseClick(kWindowName));
        if (isExitKey(key) || !renderer_.isOpen()) {
            break;
        }
    }

    renderer_.close();
    if (logger_ != nullptr) {
        logger_->log(LogLevel::Info, "UI", "Board window closed.");
    } else {
        std::cout << "Board window closed.\n";
    }
    return 0;
}

void client::ClientApplication::handleMouseClick(
    const std::optional<view::MouseClick>& click) {
    if (!click.has_value()) {
        return;
    }

    if (hitPlayButton(click->x, click->y)) {
        matchmaker_.requestPlay();
        if (logger_ != nullptr) {
            logger_->log(LogLevel::Info, "UI", "Play requested.");
        } else {
            std::cout << "Play requested.\n";
        }
        return;
    }
    if (hitRoomButton(click->x, click->y)) {
        openRoomDialog();
        return;
    }
    if (hitLeaveButton(click->x, click->y)) {
        matchmaker_.requestLeaveRoom();
        if (logger_ != nullptr) {
            logger_->log(LogLevel::Info, "UI", "Leave room requested.");
        } else {
            std::cout << "Leave room requested.\n";
        }
        return;
    }

    boardInput_.handleClick(*click, mapper_);
}

void client::ClientApplication::pruneStaleVisuals(
    const GameSnapshot& snapshot, const std::vector<MotionView>& motions) {
    std::set<Position> motion_sources;
    for (const MotionView& motion : motions) {
        motion_sources.insert(motion.from);
    }

    for (auto it = visuals_.begin(); it != visuals_.end();) {
        const Position& cell = it->first;
        if (motion_sources.count(cell) != 0) {
            ++it;
            continue;
        }

        if (cell.row < 0 || cell.row >= static_cast<int>(snapshot.cells.size())) {
            it = visuals_.erase(it);
            continue;
        }

        const std::vector<std::string>& row =
            snapshot.cells[static_cast<size_t>(cell.row)];
        if (cell.col < 0 || cell.col >= static_cast<int>(row.size()) ||
            engineTokenToAsset(row[static_cast<size_t>(cell.col)]) !=
                it->second.token) {
            it = visuals_.erase(it);
            continue;
        }

        ++it;
    }
}

graphics::PieceVisual& client::ClientApplication::ensureVisual(
    const Position& cell, const std::string& token) {
    const auto it = visuals_.find(cell);
    if (it != visuals_.end() && it->second.token == token) {
        return it->second;
    }

    return visuals_
        .insert_or_assign(cell, graphics::makePieceVisual(
                                    cache_, token, cell_size_,
                                    graphics::defaultPieceStates()))
        .first->second;
}

std::vector<view::PlacedSprite> client::ClientApplication::buildSprites(
    double dt_seconds) {
    const GameSnapshot snapshot = frameSource_.getSnapshot();
    const std::vector<MotionView> motions = frameSource_.activeMotions();
    const std::vector<RestView> rests = frameSource_.activeRests();
    const std::map<Position, const RestView*> rests_by_cell = indexRests(rests);

    std::set<Position> motion_sources;
    for (const MotionView& motion : motions) {
        motion_sources.insert(motion.from);
    }

    pruneStaleVisuals(snapshot, motions);

    std::set<Position> live_rest_cells;
    std::vector<view::PlacedSprite> sprites;

    for (int row = 0; row < static_cast<int>(snapshot.cells.size()); ++row) {
        const std::vector<std::string>& cells =
            snapshot.cells[static_cast<size_t>(row)];
        for (int col = 0; col < static_cast<int>(cells.size()); ++col) {
            const std::string& token = cells[static_cast<size_t>(col)];
            if (token.empty() || token == ".") {
                continue;
            }

            const std::string asset_code = engineTokenToAsset(token);
            if (asset_code.empty()) {
                continue;
            }

            const Position cell{row, col};
            if (motion_sources.count(cell) != 0) {
                continue;
            }

            graphics::PieceVisual& visual = ensureVisual(cell, asset_code);
            const RestView* rest = nullptr;
            const auto rest_it = rests_by_cell.find(cell);
            if (rest_it != rests_by_cell.end()) {
                rest = rest_it->second;
            }

            if (rest != nullptr) {
                live_rest_cells.insert(cell);
                graphics::Animation& anim = visual.animationFor(restState(rest->kind));
                const auto prev = rest_anim_keys_.find(cell);
                if (prev == rest_anim_keys_.end() || prev->second != rest->kind) {
                    anim.reset();
                    rest_anim_keys_[cell] = rest->kind;
                }
                anim.update(dt_seconds);
                sprites.push_back(
                    placeSprite(anim.current_frame(), row, col, cell_w_, cell_h_,
                                panel_w_));
            } else {
                rest_anim_keys_.erase(cell);
                graphics::Animation& idle =
                    visual.animationFor(graphics::kIdleState);
                idle.update(dt_seconds);
                sprites.push_back(
                    placeSprite(idle.current_frame(), row, col, cell_w_, cell_h_,
                                panel_w_));
            }
        }
    }

    for (auto it = rest_anim_keys_.begin(); it != rest_anim_keys_.end();) {
        if (live_rest_cells.count(it->first) == 0) {
            it = rest_anim_keys_.erase(it);
        } else {
            ++it;
        }
    }

    for (const MotionView& motion : motions) {
        const std::string asset_code = engineTokenToAsset(motion.piece);
        graphics::PieceVisual& visual = ensureVisual(motion.from, asset_code);
        graphics::Animation& anim = visual.animationFor(motionState(motion));
        anim.update(dt_seconds);

        const double row =
            motion.from.row + (motion.to.row - motion.from.row) * motion.progress;
        const double col =
            motion.from.col + (motion.to.col - motion.from.col) * motion.progress;
        sprites.push_back(
            placeSprite(anim.current_frame(), row, col, cell_w_, cell_h_, panel_w_));
    }

    return sprites;
}

std::vector<view::CellOverlay> client::ClientApplication::buildRestOverlays(
    const std::vector<RestView>& rests) const {
    std::vector<view::CellOverlay> overlays;
    overlays.reserve(rests.size());

    for (const RestView& rest : rests) {
        view::CellOverlay overlay;
        overlay.kind = rest.kind == RestKind::Short ? view::HighlightKind::ShortRest
                                                    : view::HighlightKind::LongRest;
        overlay.cell_x = panel_w_ + rest.at.col * cell_w_;
        overlay.cell_y = rest.at.row * cell_h_;
        overlay.cell_w = cell_w_;
        overlay.cell_h = cell_h_;
        overlay.remaining = rest.remaining;
        overlays.push_back(overlay);
    }

    return overlays;
}

std::vector<view::CellOverlay> client::ClientApplication::buildLegalMoveOverlays(
    const GameSnapshot& snapshot, const std::vector<MotionView>& motions) const {
    std::vector<view::CellOverlay> overlays;
    if (!boardInput_.hasActiveSelection()) {
        return overlays;
    }

    const std::set<Position> legal_moves = boardInput_.legalMovesFromSelection();
    if (legal_moves.empty()) {
        return overlays;
    }

    const Position selected = boardInput_.selectedCell();
    const std::string selected_token = [&snapshot, &selected]() -> std::string {
        if (selected.row < 0 || selected.row >= static_cast<int>(snapshot.cells.size())) {
            return ".";
        }
        const std::vector<std::string>& row =
            snapshot.cells[static_cast<size_t>(selected.row)];
        if (selected.col < 0 || selected.col >= static_cast<int>(row.size())) {
            return ".";
        }
        return row[static_cast<size_t>(selected.col)];
    }();

    if (selected_token.empty() || selected_token == ".") {
        return overlays;
    }

    const char mover_color = selected_token[0];
    const int cell_min = std::min(cell_w_, cell_h_);
    const int move_dot_radius = std::max(3, cell_min * 8 / 100);
    const int capture_radius = std::max(4, cell_min * 11 / 100);

    for (const Position& dest : legal_moves) {
        bool is_capture = false;
        if (dest.row >= 0 && dest.row < static_cast<int>(snapshot.cells.size())) {
            const std::vector<std::string>& row =
                snapshot.cells[static_cast<size_t>(dest.row)];
            if (dest.col >= 0 && dest.col < static_cast<int>(row.size())) {
                const std::string& token = row[static_cast<size_t>(dest.col)];
                is_capture = !token.empty() && token != "." && token[0] != mover_color;
            }
        }

        if (!is_capture) {
            for (const MotionView& motion : motions) {
                if (motion.from == motion.to && motion.from == dest &&
                    motion.piece.size() == 2 && motion.piece[0] != mover_color) {
                    is_capture = true;
                    break;
                }
            }
        }

        const std::pair<int, int> center = mapper_.cellCenterPixel(dest);
        view::CellOverlay overlay;
        overlay.center_x = center.first;
        overlay.center_y = center.second;
        overlay.radius = is_capture ? capture_radius : move_dot_radius;
        overlay.kind = is_capture ? view::HighlightKind::Capture
                                  : view::HighlightKind::Move;
        overlays.push_back(overlay);
    }

    return overlays;
}
