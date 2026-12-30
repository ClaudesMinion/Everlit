// Everlit's desktop app: on in every game with one switch, the games it knows, and each one's settings, the same as in its own menu.
// It only edits ~/.config/everlit; the layer reads a game's file when the game starts.
#include "../core/extent.hpp"
#include "../layer/input.hpp"
#include "../layer/lsfg.hpp"
#include "../layer/profile.hpp"
#include "gamefile.hpp"
#include "setup.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <QAbstractButton>
#include <QApplication>
#include <QButtonGroup>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QStyle>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>
#include <QWheelEvent>
#include <linux/input-event-codes.h>

namespace fs = std::filesystem;
using amdnr::Settings;

// Warm grays with one accent, red. A list of games beside a page of cards
static const char* kLook = R"(
QWidget#window, QWidget#page, QScrollArea { background: #262624; border: none; }
QWidget#side, QWidget#list, QScrollArea#games { background: #1f1e1d; border: none; }
QLabel { color: #f5f4ee; }
QLabel#brand { font-size: 13pt; font-weight: 500; }
QLabel#detail, QLabel#value { color: #a6a39a; }
QLabel#caps { color: #8f8c84; font-size: 9pt; font-weight: 500; }
QLabel#head { color: #f5f4ee; font-weight: 500; }
QLabel#name { color: #e5e3da; }
QLabel#name:disabled, QLabel#value:disabled { color: #6b6963; }
QWidget#track { background: #1f1e1d; border-radius: 8px; }
QPushButton { outline: none; }
QPushButton#pill { color: #a6a39a; background: transparent; border: 1px solid transparent; border-radius: 6px; padding: 0 4px; min-height: 26px; max-height: 26px; }
QPushButton#pill:hover { color: #f5f4ee; }
QPushButton#pill:checked { background: #45443f; border-color: #54524c; color: #f5f4ee; }
QPushButton#pill:disabled { color: #5c5a55; }
QPushButton#pill:checked:disabled { background: #33322f; border-color: #33322f; color: #7a7871; }
QPushButton#flat { color: #e5e3da; background: #3a3936; border: 1px solid #4a4944; border-radius: 8px; padding: 0 14px; min-height: 30px; max-height: 30px; }
QPushButton#flat:hover { background: #45443f; color: #f5f4ee; }
QPushButton#danger { color: #ffffff; background: #d5161e; border: 1px solid #d5161e; border-radius: 8px; padding: 0 14px; min-height: 30px; max-height: 30px; }
QPushButton#danger:hover { background: #ed1c24; border-color: #ed1c24; }
QPushButton#muted { color: #a6a39a; background: transparent; border: 1px solid transparent; border-radius: 8px; padding: 0 8px; min-height: 30px; max-height: 30px; }
QPushButton#muted:hover { color: #f5f4ee; background: #33322f; }
QPushButton#game, QPushButton#back { color: #c9c6bc; background: transparent; border: 1px solid transparent; border-radius: 8px; padding: 0 10px; min-height: 32px; max-height: 32px; text-align: left; }
QPushButton#game:hover, QPushButton#back:hover { background: #2b2a28; color: #f5f4ee; }
QPushButton#game[here="true"], QPushButton#back[here="true"] { background: #353430; color: #f5f4ee; }
QPushButton#pill:focus, QPushButton#flat:focus, QPushButton#danger:focus, QPushButton#muted:focus, QPushButton#game:focus, QPushButton#back:focus { border-color: #a6a39a; }
QLineEdit { color: #f5f4ee; background: #1f1e1d; border: 1px solid #45443f; border-radius: 8px; padding: 0 10px; min-height: 30px; max-height: 30px; selection-background-color: #ed1c24; }
QLineEdit:focus { border-color: #8f8c84; }
QSlider { min-height: 26px; max-height: 26px; }
QSlider::groove:horizontal { height: 4px; border-radius: 2px; background: #45443f; }
QSlider::sub-page:horizontal { height: 4px; border-radius: 2px; background: #ed1c24; }
QSlider::handle:horizontal { width: 16px; height: 16px; margin: -6px 0; border-radius: 8px; background: #f5f4ee; }
QSlider::sub-page:horizontal:disabled { background: #5c5a55; }
QSlider::handle:horizontal:disabled { background: #7a7871; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: #45443f; border-radius: 3px; min-height: 40px; }
QScrollBar::handle:vertical:hover { background: #5c5a55; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical, QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: none; border: none; height: 0; }
QPlainTextEdit { color: #c9c6bc; background: #1f1e1d; border: 1px solid #45443f; border-radius: 8px; padding: 8px; selection-background-color: #ed1c24; }
QToolTip { color: #f5f4ee; background: #1a1918; border: 1px solid #45443f; padding: 6px; }
)";

// The icon's drawing (docs/images/everlit.svg), for the window and the corner of its list
static QPixmap mark(int size, qreal dpr) {
    QPixmap m(int(std::ceil(size * dpr)), int(std::ceil(size * dpr))); m.fill(Qt::transparent); m.setDevicePixelRatio(dpr);
    QPainter p(&m); p.setRenderHint(QPainter::Antialiasing); p.scale(size / 256.0, size / 256.0);
    p.setPen(QPen(QColor(0x45, 0x44, 0x3f), 4)); p.setBrush(QColor(0x30, 0x30, 0x2e)); p.drawRoundedRect(QRectF(10, 10, 236, 236), 56, 56);
    p.translate(128, 128); p.scale(1.25, 1.25); p.translate(-128, -128);   // larger than in the icon: it is shown small
    QLinearGradient spine(0, 65, 0, 190); spine.setColorAt(0, QColor(0xf0, 0xf0, 0xf1)); spine.setColorAt(1, QColor(0x8e, 0x8e, 0x94));
    p.setPen(Qt::NoPen);
    const auto bar = [&](QRectF at, const QBrush& b) { p.setBrush(b); p.drawRoundedRect(at, 13.75, 13.75); };
    bar({75.5, 65.5, 27.5, 125}, spine); bar({75.5, 65.5, 105, 27.5}, QColor(0xf0, 0xf0, 0xf1)); bar({75.5, 163, 105, 27.5}, QColor(0x8e, 0x8e, 0x94)); bar({113, 114.25, 50, 27.5}, QColor(0xed, 0x1c, 0x24));
    return m;
}
// Soft, round letters, drawn in their own shape instead of on the pixel grid
static QFont face(double points, QFont::Weight weight = QFont::Normal) {
    QFont f; f.setFamilies({"Cantarell", "Adwaita Sans", "Inter", "Noto Sans"}); f.setPointSizeF(points); f.setWeight(weight); f.setHintingPreference(QFont::PreferNoHinting); return f;
}
static void dress(QApplication& app) { app.setStyle("Fusion"); app.setFont(face(10.5)); app.setStyleSheet(kLook); }

// Rows on a soft panel, a thin line between those that show
class Card : public QWidget {
public:
    Card() { rows = new QVBoxLayout(this); rows->setContentsMargins(16, 4, 16, 4); rows->setSpacing(0); }
    QVBoxLayout* rows;
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing); p.setPen(QPen(QColor(0x3e, 0x3d, 0x39), 1)); p.setBrush(QColor(0x30, 0x30, 0x2e));
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);
        bool first = true;
        for (int i = 0; i < rows->count(); ++i) if (const QWidget* w = rows->itemAt(i)->widget(); w && !w->isHidden()) { if (!first) p.fillRect(QRectF(16, w->y(), width() - 32, 1), QColor(0x3e, 0x3d, 0x39)); first = false; }
    }
};

// An on/off switch, red when on
class Switch : public QAbstractButton {
public:
    explicit Switch(int high = 22) : w_(high * 9 / 5), h_(high) { setCheckable(true); setCursor(Qt::PointingHandCursor); setFocusPolicy(Qt::TabFocus); }
    QSize sizeHint() const override { return {w_ + 4, h_ + 4}; }
protected:
    void focusInEvent(QFocusEvent* e) override { keys_ = e->reason() == Qt::TabFocusReason || e->reason() == Qt::BacktabFocusReason; QAbstractButton::focusInEvent(e); }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
        const QRectF r((width() - w_) / 2.0, (height() - h_) / 2.0, w_, h_);
        const bool on = isChecked(), live = isEnabled();
        p.setPen(Qt::NoPen);
        p.setBrush(!live ? QColor(0x3a, 0x39, 0x36) : on ? QColor(0xed, 0x1c, 0x24) : QColor(0x54, 0x52, 0x4c));
        p.drawRoundedRect(r, h_ / 2.0, h_ / 2.0);
        const qreal d = h_ - 6;
        p.setBrush(!live ? QColor(0x6b, 0x69, 0x63) : on ? QColor(0xff, 0xff, 0xff) : QColor(0xd6, 0xd3, 0xc9));
        p.drawEllipse(QRectF(on ? r.right() - d - 3 : r.left() + 3, r.top() + 3, d, d));
        if (hasFocus() && keys_) { p.setBrush(Qt::NoBrush); p.setPen(QPen(QColor(0xf0, 0xf0, 0xf1), 1)); p.drawRoundedRect(r.adjusted(-1.5, -1.5, 1.5, 1.5), h_ / 2.0 + 1.5, h_ / 2.0 + 1.5); }
    }
private:
    int w_, h_;
    bool keys_ = false;
};
// The wheel scrolls the page, it never moves a value it happens to pass over
class Slider : public QSlider {
public:
    Slider() : QSlider(Qt::Horizontal) { setFocusPolicy(Qt::TabFocus); }
protected:
    void wheelEvent(QWheelEvent* e) override { e->ignore(); }
};

#include "setup_page.hpp"

// What the menu asks the game's screen for, asked of the desktop
struct Desk { float refresh = 60; uint32_t w = 0, h = 0; amdnr::DisplayLight light; };

class Window : public QWidget {
public:
    std::string gpu, error;   // for the report: what the graphics check said, and what went wrong last
    explicit Window(const Desk& desk) : desk_(desk) {
        setObjectName("window"); setWindowTitle("Everlit");
        auto* l = new QHBoxLayout(this); l->setContentsMargins(0, 0, 0, 0); l->setSpacing(0);
        area_ = new QScrollArea(this); area_->setWidgetResizable(true); area_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto* side = named(new QWidget, "side"); side->setAttribute(Qt::WA_StyledBackground); side->setFixedWidth(kSide); l->addWidget(side); l->addWidget(area_, 1);
        auto* sl = new QVBoxLayout(side); sl->setContentsMargins(0, 16, 0, 8); sl->setSpacing(2);
        auto* top = new QHBoxLayout; top->setContentsMargins(18, 0, 12, 14); top->setSpacing(10);
        auto* icon = new QLabel; icon->setPixmap(mark(28, devicePixelRatioF())); top->addWidget(icon); top->addWidget(named(new QLabel("Everlit"), "brand"), 1); sl->addLayout(top);
        home_ = named(new QPushButton("General"), "back"); home_->setCursor(Qt::PointingHandCursor); home_->setFocusPolicy(Qt::TabFocus);
        connect(home_, &QPushButton::clicked, this, [this] { QTimer::singleShot(0, this, [this] { show_list(); }); });
        auto* hl = new QHBoxLayout; hl->setContentsMargins(8, 0, 8, 0); hl->addWidget(home_); sl->addLayout(hl);
        auto* caps = named(new QLabel("Games"), "caps"); caps->setContentsMargins(18, 14, 0, 4); sl->addWidget(caps);
        games_ = named(new QScrollArea, "games"); games_->setWidgetResizable(true); games_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); sl->addWidget(games_, 1);
        setMinimumSize(760, 440); resize(940, 700);
        wait_.setSingleShot(true); wait_.setInterval(200);
        connect(&wait_, &QTimer::timeout, this, [this] { flush(); });
        show_list();
    }
    ~Window() override { flush(); }
    void show_list() {
        flush(); game_.clear(); page();
        keys_ = Settings(); keys_.load(std::string());
        list_games(); heading("General");
        section("");
        auto* all = new Switch(26); all->setObjectName("everywhere"); all->setChecked(amdnr::everywhere());
        connect(all, &QAbstractButton::toggled, this, [this](bool on) {
            failed(!amdnr::edit_toml(amdnr::config_dir() / "config.toml", "# Everlit, for every game", {{"everywhere", on ? "true" : "false"}}));
        });
        auto* wide = new QWidget; auto* wl = new QHBoxLayout(wide); wl->setContentsMargins(0, 14, 0, 14); wl->setSpacing(16);
        auto* text = new QVBoxLayout; text->setSpacing(4); text->addWidget(named(new QLabel("On in every Steam and Proton game"), "head"));
        auto* about = named(new QLabel("Single games can be switched off in the list. New games start with NR off."), "detail"); about->setWordWrap(true); text->addWidget(about);
        wl->addLayout(text, 1); wl->addWidget(all, 0, Qt::AlignVCenter); card_->rows->addWidget(wide);

        section("Add another program");
        auto* add = new QWidget; auto* al = new QHBoxLayout(add); al->setContentsMargins(0, 12, 0, 12); al->setSpacing(10);
        auto* name = new QLineEdit; name->setPlaceholderText("File name, such as Game.exe"); name->setToolTip("For games started by neither Steam nor Proton.");
        auto* go = named(new QPushButton("Add"), "flat"); go->setCursor(Qt::PointingHandCursor);
        const auto put = [this, name] {
            const std::string g = name->text().trimmed().toStdString(); std::error_code ec;
            if (g.empty() || g[0] == '.' || g.find('/') != std::string::npos) return;
            if (!fs::exists(Settings::game_file(g), ec)) failed(!Settings().save_game(g));
            QTimer::singleShot(0, this, [this] { show_list(); });
        };
        connect(go, &QPushButton::clicked, this, put); connect(name, &QLineEdit::returnPressed, this, put);
        al->addWidget(name, 1); al->addWidget(go); card_->rows->addWidget(add);

        section("Hotkeys");
        hotkey("Open menu", 1); hotkey("On or off", 2);
        if (const auto placed = gamefile::all(); !placed.empty()) {
            section("Game data files");
            auto* remove = named(new QPushButton("Remove all"), "flat"); remove->setCursor(Qt::PointingHandCursor);
            connect(remove, &QPushButton::clicked, this, [this] {
                QString said; for (const auto& e : gamefile::all()) { const std::string s = gamefile::remove(e.game); drop(e.game); if (!s.empty()) said += shown(e.game) + ": " + QString::fromStdString(s) + "\n"; }
                QTimer::singleShot(0, this, [this, said] { show_list(); if (!said.isEmpty()) note(said.trimmed()); });
            });
            QStringList in; for (const auto& e : placed) in += shown(e.game);
            row(QString("In %1 %2").arg(placed.size()).arg(placed.size() == 1 ? "game" : "games"), remove, "Puts every game's own file back: " + in.join(", ") + ". Do this before uninstalling Everlit.");
        }
        section("Help");
        auto* tell = named(new QPushButton("Report"), "flat"); tell->setCursor(Qt::PointingHandCursor); connect(tell, &QPushButton::clicked, this, [this] { QTimer::singleShot(0, this, [this] { show_report(); }); });
        row("Something is wrong", tell, "Shows a text file with your card, driver, settings and the last game's log. You read it first; nothing is sent.");
        if (!setup::payload().empty()) {
            auto* away = named(new QPushButton("Remove Everlit"), "muted"); away->setCursor(Qt::PointingHandCursor); row("Version " + QString::fromStdString(setup::version()), away, "Takes Everlit out of your home folder again.");
            auto* sure = new QWidget; sure->setProperty("uninstall", true); auto* sl = new QHBoxLayout(sure); sl->setContentsMargins(0, 8, 0, 12); sl->setSpacing(10); auto* ask = named(new QLabel("Every game's own files go back first. Remove the settings and the network too?"), "detail"); ask->setWordWrap(true);
            auto *no = named(new QPushButton("Cancel"), "flat"), *keep = named(new QPushButton("Keep them"), "flat"), *all = named(new QPushButton("Remove all"), "danger"); sl->addWidget(ask, 1); sl->addWidget(no); sl->addWidget(keep); sl->addWidget(all); sure->hide(); card_->rows->addWidget(sure);
            connect(away, &QPushButton::clicked, this, [sure] { sure->setVisible(sure->isHidden()); }); connect(no, &QPushButton::clicked, this, [sure] { sure->hide(); });
            const auto go = [this, sure](bool everything) { wait_.stop(); game_.clear(); sure->hide(); const std::string wrong = setup::remove(everything); if (!wrong.empty()) { error = wrong; note(QString::fromStdString(wrong)); return; } if (gone) gone(); };
            connect(keep, &QPushButton::clicked, this, [go] { go(false); }); connect(all, &QPushButton::clicked, this, [go] { go(true); });
        }
        else row("Version", named(new QLabel(EVERLIT_VERSION ", built from source"), "detail"), "");
        finish();
    }
    std::function<void()> gone;   // Everlit has just been removed
    void show_report() {
        flush(); game_.clear(); page(); heading("Report", "Read it, save it, then attach it to a report on GitHub. Nothing is sent by itself.");
        if (gpu.empty() && !setup::payload().empty()) { QProcess p; p.start(QString::fromStdString((setup::payload() / "everlit-gpu").string()), {"check"}); if (p.waitForFinished(8000)) gpu = p.readAllStandardOutput().toStdString(); }
        const auto screen = QString("%1x%2, %3 Hz%4").arg(desk_.w).arg(desk_.h).arg(desk_.refresh, 0, 'f', 0).arg(desk_.light.peak > 0 ? ", HDR" : "").toStdString();
        all_->addSpacing(16); auto* t = new QPlainTextEdit(QString::fromStdString(setup::report(gpu, screen, error))); t->setMinimumHeight(380); QFont f("monospace"); f.setStyleHint(QFont::Monospace); f.setPointSizeF(9.5); t->setFont(f); all_->addWidget(t, 1); all_->addSpacing(12);
        auto* foot = new QWidget; auto* l = new QHBoxLayout(foot); l->setContentsMargins(0, 0, 0, 0); l->setSpacing(10); auto* said = named(new QLabel, "detail"); said->setProperty("note", true); auto *git = named(new QPushButton("Open GitHub"), "flat"), *save = named(new QPushButton("Save"), "danger"); for (auto* b : {git, save}) b->setCursor(Qt::PointingHandCursor);
        l->addWidget(said, 1); l->addWidget(git); l->addWidget(save); all_->addWidget(foot);
        connect(save, &QPushButton::clicked, this, [this, t, said] {   // as it stands in the window: lines can be taken out first
            const fs::path to = amdnr::data_dir() / "report.txt"; const bool ok = amdnr::write_file(to, t->toPlainText().toStdString()); said->setText(ok ? "Saved as report.txt." : "Couldn't save."); if (ok && open_folder) open_folder(to.parent_path());
        });
        connect(git, &QPushButton::clicked, this, [] { QDesktopServices::openUrl(QUrl("https://github.com/ClaudesMinion/Everlit/issues/new?template=problem.md")); });
        listed_ = games();
    }
    std::function<void(const fs::path&)> open_folder = [](const fs::path& p) { QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(p.string()))); };
    void show_game(const std::string& g) {
        flush(); page(); game_ = g; fg_ = amdnr::Lsfg(); fg_.look(g); s_ = Settings(); fg_.load(s_, g); was_ = s_; stamp_ = stamp(); { const auto t = amdnr::read_toml(Settings::game_file(g)); const auto f = t.find("game_file"), u = t.find("game_file_state"); file_used_ = f != t.end() && f->second == "true" && u != t.end() && u->second == "used"; }
        custom_ = s_.limit != 0 && s_.limit != 30 && s_.limit != 60 && s_.limit != 90 && s_.limit != 120;
        list_games(); heading(shown(g), "Changes apply when the game next starts.")->setToolTip("The game's own menu wins if it saves later.");

        section("Picture");
        row("Neural rendering", toggle(&s_.on));
        row("Quality", quality_ = pills({"Native", "Quality", "Balanced", "Performance", "Ultra"}, [this] { return level(); }, [this](int v) { s_.quality = v; }));
        row("Per frame", share_ = pills({"All", "1/2", "1/3", "1/4"}, [this] { return s_.spread - 1; }, [this](int v) { s_.spread = v + 1; }), "How much of the network runs each frame. Less costs less, and its light follows the game a few frames later.");
        fovea_ = row("Foveated", toggle(&s_.foveated), "Full detail in the middle, a little coarser towards the edges.");
        row("Steady lighting", toggle(&s_.steady), "Keeps the network's light from flickering.");
        row("Protect HUD", pills({"Off", "Text", "All"}, [this] { return s_.hud; }, [this](int v) { s_.hud = v; }), "Text keeps the game's own text and menus, from the first frame. All adds maps and bars, once you move.");
        const bool have = amdnr::full_here();
        auto* const network = row("Network", pills({"Efficient", "Full"}, [this, have] { return have && s_.full ? 1 : 0; }, [this](int v) { s_.full = v == 1; }),
            have ? "Full is NVIDIA's larger network: a stronger change for about 1.7 times the GPU time. For pictures, or games with a lot of frame rate to spare. Used from the game's next start." : "Run setup again to add the Full network.");
        network->findChildren<QPushButton*>()[1]->setEnabled(have); full_ = have;

        section("Look");
        static const char* const kAbout[3] = {"The network's own look.", "Softer contrast. Detail starts at 60% to stay steady.", "The network's film-like grade."};
        auto* style = pills({"Standard", "Natural", "Cinematic"}, [this] { return s_.style; }, [this](int v) {
            for (float* d : {&s_.detail, &s_.skin}) if (std::fabs(*d - amdnr::kStyleDetail[s_.style]) < 0.01f) *d = amdnr::kStyleDetail[v];   // not one of the player's own
            s_.style = v;
        });
        const auto each = style->findChildren<QPushButton*>(); for (int n = 0; n < each.size(); ++n) each[n]->setToolTip(kAbout[n]);
        row("Style", style);
        row("Strength", percent(&s_.strength, 0, 100, 1), "How much of the network's change is shown. Costs nothing.");
        row("Light", percent(&s_.light, 0, 200, 5), "How strongly the network relights the picture.");
        row("Scenery detail", percent(&s_.detail, 0, 100, 5), "The network's fine texture on everything but skin. Lower is steadier in motion.");
        row("Skin detail", percent(&s_.skin, 0, 100, 5), "Its fine texture on faces, arms and hands, which it finds itself.");
        row("Colour", percent(&s_.colour, 0, 100, 5), "0% keeps the game's own colours and takes only light and detail.");
        row("Sharpen", percent(&s_.sharpen, 0, int(100 * Settings::kMaxSharpen + 0.5f), 5), "Sharpens what the network adds. The game's own picture stays as it is.");
        row("Grain", percent(&s_.grain, 0, 100, 5), "Fine grain over the network's change. Hides flicker at small sizes.");
        row("Highlights", toggle(&s_.keep_lights), "Keeps the game's own colour in bright lights.");

        section("Multi-pass");
        row("Passes", pills({"1", "2", "3"}, [this] { return s_.passes - 1; }, [this](int v) { s_.passes = v + 1; }), "The network runs again on its own answer: more texture, light and shadow, for more GPU time.");
        passes_ = {row("Performance", toggle(&s_.pass2_performance), "Runs the further passes at about half the pixels. A little of what they add is lost."),
                   row("Strength", percent(&s_.pass2_strength, 0, 100, 1), "How much of what the further passes add is shown. Costs nothing."),
                   row("Keep colours", toggle(&s_.pass2_colours), "Takes only light, shadow and texture from the further passes. Off, they wash warm light out.")};

        const int top = desk_.refresh > 0 ? int(std::lround(desk_.refresh)) : 240;
        section("Frame rate");
        static const int kFps[5] = {0, 30, 60, 90, 120};
        limit_ = row("Frame limit", pills({"Off", "30", "60", "90", "120", "Custom"}, [this] { if (!custom_) for (int n = 0; n < 5; ++n) if (s_.limit == kFps[n]) return n; return 5; },
            [this](int v) { custom_ = v == 5; if (!custom_) s_.limit = kFps[v]; else if (!s_.limit) s_.limit = 60; }), "Holds the game to this frame rate.");
        custom_row_ = row("Custom", slider(20, top, 1, " fps", [this] { return s_.limit; }, [this](int v) { s_.limit = v; custom_ = true; }));
        smooth_ = row("Framerate smoothing", toggle(&s_.smooth, [this] { if (s_.smooth) { s_.limit = 0; custom_ = false; } }), "Holds the game just below the rate it reaches by itself. Fewer stutters and dips; it can't remove all of them. Sets the frame limit to Off.");

        section("Frame generation");
        const auto own = [this] { s_.fg_own = true; };
        const QString problem = QString::fromStdString(fg_.look_problem());
        QWidget* model = fg_.models() ? pills({"4.0", "3.1"}, [this] { return fg_.v4(s_) ? 0 : 1; }, [this](int v) { s_.fg_v4 = v == 0; s_.fg_own = true; }) : nullptr;
        auto* fast = new Switch; connect(fast, &QAbstractButton::clicked, this, [this](bool on) { s_.fg_performance = on; s_.fg_own = true; changed(); });
        refresh_.push_back([this, fast] { fast->setChecked(s_.fg_performance && !fg_.v4(s_)); });   // its own setting stays, for 3.1
        fg_rows_ = {row("Frame generation", toggle(&s_.fg, own), problem)};
        if (model) fg_rows_ += model_ = row("Model", model, fg_.v4_files() ? "4.0 is cleaner. 3.1 costs less at 2x." : amdnr::Lsfg::kNoV4);
        fg_rows_ += QList<QWidget*>{
                    row("Multiplier", pills(amdnr::kAutoFg ? QStringList{"2x", "3x", "4x", "Auto"} : QStringList{"2x", "3x", "4x"}, [this] { return s_.fg_auto ? 3 : s_.fg_multiplier - 2; }, [this](int v) {
                        s_.fg_own = true; s_.fg_auto = v == 3; if (!s_.fg_auto) { s_.fg_multiplier = v + 2; return; }
                        if (!s_.fg_target_own && desk_.refresh > 0) { s_.fg_target = std::max(30, int((desk_.refresh - 3) / 5) * 5); s_.fg_target_own = true; }   // just inside VRR
                    })),
                    target_ = row("Target", slider(30, top, 1, " fps", [this] { return s_.fg_target; }, [this](int v) { s_.fg_target = v; s_.fg_own = s_.fg_target_own = true; }), "Frames shown per second."),
                    row("Flow scale", percent(&s_.fg_flow, 25, 100, 1, own), "Lower costs less GPU time."),
                    fast_ = row("Performance", fast, "Costs less GPU time. Only LSFG 3.1 has it.")};

        if (const char* what = !problem.isEmpty() ? nullptr : !fg_.models() ? amdnr::Lsfg::kOld : !fg_.v4_files() ? amdnr::Lsfg::kNoV4 : nullptr; what || !problem.isEmpty()) {
            auto* note = named(new QLabel(what ? QString(what) : problem), "detail"); note->setWordWrap(true); note->setContentsMargins(0, 12, 0, 12); card_->rows->addWidget(note);
        }

        section("HDR");
        row("Auto HDR", toggle(&s_.auto_hdr), "Shows an SDR game in HDR.");
        automatic_ = row("Automatic", toggle(&s_.desktop_light), "Brightness from the desktop's display settings.");
        peak_ = row("Peak", slider(300, 2000, 10, " nits", [this] { return int(std::lround(desk() ? std::clamp(desk_.light.peak / desk_.light.white * 203.0f, 300.0f, 2000.0f) : s_.peak)); }, [this](int v) { s_.peak = float(v); }), "Your display's brightest white.");
        paper_ = row("Paper white", slider(80, 500, 1, " nits", [this] { return int(std::lround(desk() ? 203.0f : s_.paper_white)); }, [this](int v) { s_.paper_white = float(v); }),
            "The same value as the game's own paper white or menu brightness. Used when the game runs in HDR. With Auto HDR: how bright the game's white is.");

        section("Game data");
        row("Game data", toggle(&s_.use_data), "Trial. Looks for the game's own depth and motion, over a few minutes of play, so the light follows the game more closely. Not every game has them.");
        data_file(g);
        all_->addSpacing(12);
        auto* foot = new QWidget; auto* fl = new QHBoxLayout(foot); fl->setContentsMargins(0, 0, 0, 0); fl->setSpacing(10);
        auto* remove = named(new QPushButton("Remove"), "muted"); remove->setCursor(Qt::PointingHandCursor); remove->setToolTip("Deletes this game's settings.");
        auto* sure = named(new QLabel("Delete this game's settings?"), "detail"); auto *yes = named(new QPushButton("Remove"), "danger"), *no = named(new QPushButton("Cancel"), "flat"); yes->setProperty("sure", true);
        for (QWidget* w : {static_cast<QWidget*>(sure), static_cast<QWidget*>(yes), static_cast<QWidget*>(no)}) w->hide();
        const auto ask = [remove, sure, yes, no](bool on) { remove->setVisible(!on); sure->setVisible(on); yes->setVisible(on); no->setVisible(on); };
        connect(remove, &QPushButton::clicked, this, [ask] { ask(true); }); connect(no, &QPushButton::clicked, this, [ask] { ask(false); });
        connect(yes, &QPushButton::clicked, this, [this, g] { wait_.stop(); std::error_code ec; if (const std::string s = gamefile::remove(g); gamefile::of(gamefile::all(), g)) { note(QString::fromStdString(s)); return; } fs::remove(Settings::game_file(g), ec); was_ = s_; QTimer::singleShot(0, this, [this] { show_list(); }); });
        fl->addWidget(remove); fl->addWidget(sure); fl->addStretch(1); fl->addWidget(no); fl->addWidget(yes); all_->addWidget(foot);
        dim(); finish();
    }
    void flush() {   // only what was changed here: the game may have written the rest since
        wait_.stop(); if (game_.empty()) return;
        const auto now = s_.lines(), was = was_.lines(); amdnr::Changes c;
        const bool looks = s_.style != was_.style || s_.detail != was_.detail || s_.skin != was_.skin;   // where one is missing it follows from the others
        for (const auto& x : now) if (std::find(was.begin(), was.end(), x) == was.end() || (looks && (x.first == "style" || x.first == "detail" || x.first == "skin_detail"))) c.push_back(x);
        if (s_.full != was_.full) c.push_back({"network", s_.full ? std::optional<std::string>("\"full\"") : std::nullopt});   // the game's menu never writes this one
        if (c.empty()) return;
        failed(!write(game_, c)); was_ = s_; stamp_ = stamp();
    }
    Settings& settings() { return s_; }

protected:
    void closeEvent(QCloseEvent* e) override { flush(); QWidget::closeEvent(e); }
    void changeEvent(QEvent* e) override {   // back from the game: it may have saved
        if (e->type() == QEvent::ActivationChange && isActiveWindow() && !wait_.isActive() && !bind_) {
            if (game_.empty()) { if (games() != listed_) QTimer::singleShot(0, this, [this] { show_list(); }); }
            else if (stamp() != stamp_) QTimer::singleShot(0, this, [this, g = game_] { std::error_code ec; if (fs::exists(Settings::game_file(g), ec)) show_game(g); else { was_ = s_; show_list(); } });
        }
        QWidget::changeEvent(e);
    }
    bool eventFilter(QObject* o, QEvent* e) override {
        if (!bind_ || (e->type() != QEvent::KeyPress && e->type() != QEvent::ShortcutOverride && e->type() != QEvent::MouseButtonPress)) return QWidget::eventFilter(o, e);
        if (e->type() == QEvent::ShortcutOverride) { e->accept(); return true; }
        if (e->type() == QEvent::MouseButtonPress) { stop_binding(); return false; }
        const int code = int(static_cast<QKeyEvent*>(e)->nativeScanCode()) - 8;   // X11's and Wayland's codes are the kernel's plus 8
        if (code != KEY_ESC && !amdnr::key_name(code).empty()) {
            int &mine = bind_ == 1 ? keys_.key_menu : keys_.key_toggle, &other = bind_ == 1 ? keys_.key_toggle : keys_.key_menu;
            if (code == other) other = mine;   // swap: the two are never the same key
            mine = code; failed(!keys_.save_keys());
        }
        stop_binding(); return true;
    }

private:
    template <class T> static T* named(T* w, const char* name) { w->setObjectName(name); return w; }
    static QString shown(const std::string& g) { QString s = QString::fromStdString(g); return s.endsWith(".exe", Qt::CaseInsensitive) ? s.chopped(4) : s; }
    static std::vector<std::string> games() {   // the last used first
        std::vector<std::pair<fs::file_time_type, std::string>> v; std::error_code ec;
        for (fs::directory_iterator i(amdnr::config_dir() / "games", ec), end; !ec && i != end; i.increment(ec)) if (i->path().extension() == ".toml") v.push_back({fs::last_write_time(i->path(), ec), i->path().stem().string()});
        std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
        std::vector<std::string> o; for (auto& x : v) o.push_back(x.second); return o;
    }
    fs::file_time_type stamp() const { std::error_code ec; return fs::last_write_time(Settings::game_file(game_), ec); }
    // The file keeps its time: that is when the game was last played, and the list goes by it
    static bool write(const std::string& g, const amdnr::Changes& c) {
        const fs::path p = Settings::game_file(g); std::error_code ec; const auto t = fs::last_write_time(p, ec); const bool there = !ec;
        if (!amdnr::edit_toml(p, "# Everlit, settings of this game (written by its menu)", c)) return false;
        if (there) fs::last_write_time(p, t, ec);
        return true;
    }
    static void drop(const std::string& g) { if (std::error_code ec; !gamefile::of(gamefile::all(), g) && fs::exists(Settings::game_file(g), ec)) write(g, {{"game_file", std::nullopt}, {"game_file_state", std::nullopt}}); }
    void note(const QString& t) { auto* n = named(new QLabel(t), "detail"); n->setProperty("note", true); n->setWordWrap(true); n->setContentsMargins(0, 12, 0, 12); card_->rows->addWidget(n); }
    // The file's row: only where the game has a file ours can stand in for
    void data_file(const std::string& g) {
        const auto t = amdnr::read_toml(Settings::game_file(g)); const auto get = [&](const char* k) { const auto i = t.find(k); return i == t.end() ? std::string() : i->second; };
        const auto records = gamefile::all(); const bool ours = gamefile::of(records, g), on = ours && gamefile::placed(g); const gamefile::Seen s = gamefile::look(get("game_folder")); std::error_code ec;
        if (!ours && (s.file.empty() || !fs::exists(gamefile::source(s.kind), ec))) return;
        auto* b = new Switch; b->setChecked(on); b->setEnabled(on || !s.guarded);
        row("Game data file", b, !b->isEnabled() ? "Not available: this game uses anti-cheat." : "Places one file in the game's folder so Everlit can read depth and motion from the game itself. The original is kept and put back when this is switched off. Restart the game after changing it.");
        if (on && get("game_file_state") == "silent") note("Turn on FSR or XeSS in the game.");
        auto* sure = new QWidget; auto* l = new QHBoxLayout(sure); l->setContentsMargins(0, 8, 0, 12); l->setSpacing(10); auto *yes = named(new QPushButton("Place file"), "flat"), *no = named(new QPushButton("Cancel"), "flat"); yes->setProperty("place", true);
        auto* ask = named(new QLabel(QString("Places %1 in %2. The game's own is kept beside it.").arg(QString::fromStdString(s.file.filename().string()), QString::fromStdString(s.file.parent_path().string()))), "detail"); ask->setWordWrap(true);
        l->addWidget(ask, 1); l->addWidget(no); l->addWidget(yes); sure->hide(); card_->rows->addWidget(sure);
        const auto again = [this, g](const std::string& say) { QTimer::singleShot(0, this, [this, g, say] { show_game(g); if (!say.empty() && card_) note(QString::fromStdString(say)); }); };
        connect(b, &QAbstractButton::clicked, this, [this, g, b, sure, on, again](bool v) {
            if (v && !on) { sure->show(); b->setChecked(false); return; }
            sure->hide(); flush(); const std::string say = gamefile::remove(g); drop(g); again(say);
        });
        connect(no, &QPushButton::clicked, this, [sure] { sure->hide(); });
        connect(yes, &QPushButton::clicked, this, [this, g, s, again] {
            flush(); const std::string say = gamefile::place(g, s); if (gamefile::placed(g)) failed(!write(g, {{"game_file", "true"}, {"game_file_state", std::nullopt}})); again(say);
        });
    }
    void failed(bool yes) { setWindowTitle(yes ? "Everlit: couldn't save" : "Everlit"); }
    bool desk() const { return s_.auto_hdr && s_.desktop_light && desk_.light.peak > 0 && desk_.light.white > 0; }   // then as the layer has it: white at 203 nits, the peak as far above it as the display's

    void page() {
        stop_binding(); refresh_.clear(); passes_.clear(); fg_rows_.clear(); card_ = nullptr; model_ = nullptr;
        auto* w = named(new QWidget, "page"); auto* across = new QHBoxLayout(w); across->setContentsMargins(32, 28, 32, 32);
        auto* column = new QWidget; column->setMaximumWidth(680); across->addStretch(1); across->addWidget(column, 1000); across->addStretch(1);   // in the middle of a wide window
        all_ = new QVBoxLayout(column); all_->setSpacing(0); all_->setContentsMargins(0, 0, 0, 0);
        area_->setWidget(w);   // deletes the page before
    }
    void finish() { listed_ = games(); all_->addStretch(1); }
    // The list beside the page: each game with its switch, the last played first
    void list_games() {
        const int at = games_->verticalScrollBar()->value(); const auto here = [](QWidget* w, bool on) { w->setProperty("here", on); w->style()->unpolish(w); w->style()->polish(w); };
        here(home_, game_.empty());
        auto* w = named(new QWidget, "list"); auto* l = new QVBoxLayout(w); l->setContentsMargins(8, 0, 8, 0); l->setSpacing(2);
        const auto found = games();
        for (const std::string& g : found) {
            auto* line = new QWidget; auto* row = new QHBoxLayout(line); row->setContentsMargins(0, 0, 4, 0); row->setSpacing(6);
            auto* open = named(new QPushButton, "game"); open->setCursor(Qt::PointingHandCursor); open->setFocusPolicy(Qt::TabFocus); open->setProperty("game", QString::fromStdString(g)); open->setMinimumWidth(10); here(open, g == game_);
            open->setText(QFontMetrics(QApplication::font()).elidedText(shown(g), Qt::ElideRight, kSide - 92)); if (open->text() != shown(g)) open->setToolTip(shown(g));
            connect(open, &QPushButton::clicked, this, [this, g] { QTimer::singleShot(0, this, [this, g] { show_game(g); }); });
            Settings s; s.load(g);
            auto* on = new Switch(18); on->setChecked(s.enabled); on->setProperty("game", QString::fromStdString(g)); on->setToolTip("Everlit in this game");
            connect(on, &QAbstractButton::toggled, this, [this, g](bool v) { failed(!write(g, {{"enabled", v ? "true" : "false"}})); if (g == game_) { s_.enabled = was_.enabled = v; stamp_ = stamp(); } });
            row->addWidget(open, 1); row->addWidget(on); l->addWidget(line);
        }
        if (found.empty()) { auto* none = named(new QLabel("None yet. A game is listed once it has run with Everlit."), "detail"); none->setWordWrap(true); none->setContentsMargins(10, 2, 8, 0); l->addWidget(none); }
        l->addStretch(1); games_->setWidget(w); QTimer::singleShot(0, this, [this, at] { games_->verticalScrollBar()->setValue(at); });
    }
    QLabel* heading(const QString& title, const QString& about = {}) {
        auto* t = named(new QLabel, "title"); const QFont f = face(22, QFont::Medium); t->setFont(f); t->setText(QFontMetrics(f).elidedText(title, Qt::ElideRight, 440)); all_->addWidget(t);
        if (!about.isEmpty()) { all_->addSpacing(4); all_->addWidget(named(new QLabel(about), "detail")); }
        return t;
    }
    void section(const QString& title) {
        all_->addSpacing(title.isEmpty() ? 18 : 24);
        if (!title.isEmpty()) { all_->addWidget(named(new QLabel(title), "head")); all_->addSpacing(8); }
        card_ = new Card; all_->addWidget(card_);
    }
    // One line: a name on the left, its control on the right. The explanation is the tooltip.
    QWidget* row(const QString& name, QWidget* control, const QString& tip = {}) {
        auto* w = new QWidget; auto* l = new QHBoxLayout(w); l->setContentsMargins(0, 0, 0, 0); l->setSpacing(12);
        auto* n = named(new QLabel(name), "name"); n->setMinimumWidth(100);
        l->addWidget(n, 1);
        if (!qobject_cast<QAbstractButton*>(control)) control->setFixedWidth(360);
        l->addWidget(control);
        w->setFixedHeight(48); w->setProperty("row", name);
        if (!tip.isEmpty()) w->setToolTip(tip.length() > 70 && !tip.contains('\n') ? "<qt>" + tip.toHtmlEscaped() + "</qt>" : tip);   // rich text wraps
        card_->rows->addWidget(w);
        return w;
    }
    void changed() { dim(); wait_.start(); }
    QWidget* pills(const QStringList& names, std::function<int()> get, std::function<void(int)> set) {
        auto* w = named(new QWidget, "track"); w->setAttribute(Qt::WA_StyledBackground); w->setFixedHeight(32); auto* l = new QHBoxLayout(w); l->setContentsMargins(2, 2, 2, 2); l->setSpacing(2);
        auto* g = new QButtonGroup(w);
        for (int n = 0; n < names.size(); ++n) {
            auto* b = named(new QPushButton(names[n]), "pill"); b->setCheckable(true); b->setCursor(Qt::PointingHandCursor); b->setFocusPolicy(Qt::TabFocus); b->setMinimumWidth(10);
            g->addButton(b, n); l->addWidget(b, 1);
        }
        // equal, unless one name needs more than its share: then each by its name
        const QFontMetrics m = QFontMetrics(QApplication::font()); int widest = 0; for (const QString& t : names) widest = std::max(widest, m.horizontalAdvance(t));
        if (int(names.size()) * (widest + 16) > 340) for (int n = 0; n < names.size(); ++n) l->setStretch(n, m.horizontalAdvance(names[n]) + 14);
        connect(g, &QButtonGroup::idClicked, this, [this, get, set](int n) { if (n != get()) { set(n); changed(); } });
        refresh_.push_back([g, get] { if (auto* b = g->button(get())) b->setChecked(true); });
        return w;
    }
    Switch* toggle(bool* v, std::function<void()> then = {}) {
        auto* b = new Switch;
        connect(b, &QAbstractButton::clicked, this, [this, v, then](bool on) { *v = on; if (then) then(); changed(); });
        refresh_.push_back([b, v] { b->setChecked(*v); });
        return b;
    }
    QWidget* slider(int from, int to, int step, const QString& unit, std::function<int()> get, std::function<void(int)> set) {
        auto* w = new QWidget; auto* l = new QHBoxLayout(w); l->setContentsMargins(0, 0, 0, 0); l->setSpacing(10);
        auto* s = new Slider; auto* n = named(new QLabel, "value");
        s->setRange(from, to); s->setSingleStep(step); s->setPageStep(std::max(step, (to - from) / 10));
        n->setFixedWidth(n->fontMetrics().horizontalAdvance("2000 nits")); n->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        connect(s, &QSlider::valueChanged, this, [this, s, step, set, to](int v) { const int r = std::min(to, (v + step / 2) / step * step); if (r != v) { s->setValue(r); return; } set(r); changed(); });
        refresh_.push_back([s, n, get, unit] { const QSignalBlocker quiet(s); s->setValue(get()); n->setText(QString::number(get()) + unit); });
        l->addWidget(s, 1); l->addWidget(n);
        return w;
    }
    QWidget* percent(float* v, int from, int to, int step, std::function<void()> then = {}) {
        return slider(from, to, step, "%", [v] { return int(std::lround(*v * 100)); }, [v, then](int n) { *v = float(n) / 100; if (then) then(); });
    }
    void hotkey(const char* name, int which) {
        auto* b = named(new QPushButton, "flat"); b->setCursor(Qt::PointingHandCursor); b->setMinimumWidth(130); b->setFocusPolicy(Qt::TabFocus);
        connect(b, &QPushButton::clicked, this, [this, which] { const bool same = bind_ == which; stop_binding(); if (!same) { bind_ = which; qApp->installEventFilter(this); } refresh(); });
        refresh_.push_back([this, b, which] { b->setText(bind_ == which ? "Press a key" : QString::fromStdString(amdnr::key_name(which == 1 ? keys_.key_menu : keys_.key_toggle))); });
        row(name, b, "Select, then press the new key. Esc cancels. The game sees these keys too."); refresh();
    }
    void stop_binding() { if (!bind_) return; bind_ = 0; qApp->removeEventFilter(this); refresh(); }
    void refresh() { for (auto& f : refresh_) f(); }
    int level() const { return s_.quality == 4 && desk_.w && !amdnr::extent::offered(AMDNR_PRESET_FASTEST, desk_.w, full_ && s_.full) ? 3 : s_.quality; }   // the one that runs
    void dim() {   // the menu's own rules for what is greyed and what is shown
        refresh();
        static constexpr AmdnrPreset kPreset[5] = {AMDNR_PRESET_NATIVE, AMDNR_PRESET_HIGH, AMDNR_PRESET_BALANCED, AMDNR_PRESET_FASTER, AMDNR_PRESET_FASTEST};
        if (desk_.w) {
            const auto p = quality_->findChildren<QPushButton*>();
            for (int n = 0; n < 5; ++n) {
                uint32_t w = 0, h = 0; const bool f = amdnr::extent::preset_extent(kPreset[n], s_.foveated, desk_.w, desk_.h, &w, &h, full_ && s_.full), good = amdnr::extent::offered(kPreset[n], desk_.w, full_ && s_.full);
                p[n]->setEnabled(good);
                p[n]->setToolTip(!good ? QString("Too small for the Full network.") : QString("%1%2×%3").arg(n == 4 ? "Ultra Performance\n" : "").arg(w).arg(h)); if (n == level()) fovea_->setEnabled(f);
            }
        }
        const auto shares = share_->findChildren<QPushButton*>();
        for (int n : {2, 3}) shares[n]->setToolTip(QString("Best from about %1 fps. Moving edges are cleaner with the game's motion data.").arg(n == 2 ? 60 : 120));
        for (QWidget* w : passes_) w->setEnabled(s_.passes > 1);
        const bool can = fg_.look_problem().empty(), by_fg = can && s_.fg && s_.fg_auto;   // Auto sets the limit itself
        limit_->setEnabled(!by_fg && !s_.smooth); smooth_->setEnabled(!by_fg); custom_row_->setEnabled(!by_fg);
        for (QWidget* w : fg_rows_) for (QObject* c : w->children()) if (auto* k = qobject_cast<QWidget*>(c)) k->setEnabled(can && !(w == fast_ && fg_.v4(s_)));   // the row itself stays, for its tooltip
        if (model_) model_->findChildren<QPushButton*>()[0]->setEnabled(can && fg_.v4_files());
        custom_row_->setVisible(custom_ && !s_.smooth); target_->setVisible(s_.fg_auto); automatic_->setVisible(s_.auto_hdr && desk_.light.peak > 0);
        peak_->setEnabled(s_.auto_hdr && !desk()); paper_->setEnabled(!desk());
    }

    Desk desk_;
    static constexpr int kSide = 256;
    QScrollArea *area_, *games_; QPushButton* home_; QVBoxLayout* all_ = nullptr; Card* card_ = nullptr; QTimer wait_;
    std::string game_; std::vector<std::string> listed_; fs::file_time_type stamp_;
    Settings s_, was_, keys_; amdnr::Lsfg fg_; bool custom_ = false, file_used_ = false; int bind_ = 0;
    std::vector<std::function<void()>> refresh_; QList<QWidget*> passes_, fg_rows_;
    bool full_ = false;   // the Full network's files are here
    QWidget *quality_ = nullptr, *share_ = nullptr, *model_ = nullptr, *fast_ = nullptr, *fovea_ = nullptr, *limit_ = nullptr, *custom_row_ = nullptr, *smooth_ = nullptr, *target_ = nullptr, *automatic_ = nullptr, *peak_ = nullptr, *paper_ = nullptr;
};

#ifndef EVERLIT_APP_TEST
int main(int argc, char** argv) {
    QApplication app(argc, argv);
    app.setApplicationName("everlit"); app.setApplicationDisplayName("Everlit"); app.setDesktopFileName("everlit"); app.setWindowIcon(QIcon::fromTheme("everlit", QIcon(mark(128, 1))));
    dress(app);
    Desk d; d.refresh = amdnr::display_refresh(); d.light = amdnr::display_light();
    for (QScreen* s : app.screens()) if (s == app.primaryScreen() || !d.w) { d.w = uint32_t(std::lround(s->size().width() * s->devicePixelRatio())); d.h = uint32_t(std::lround(s->size().height() * s->devicePixelRatio())); }
    if (d.refresh <= 0 && app.primaryScreen()) d.refresh = float(app.primaryScreen()->refreshRate());
    std::unique_ptr<Window> w; std::unique_ptr<SetupPage> first; std::string gpu, error;
    const auto window = [&] { w = std::make_unique<Window>(d); w->gpu = gpu; w->error = error; w->gone = [&] { w->hide(); app.quit(); }; w->show(); };
    if (setup::payload().empty() || setup::current()) window();
    else {
        std::error_code ec; first = std::make_unique<SetupPage>(d.w, d.h, fs::exists(setup::data_dir() / "version", ec));
        first->done = [&] { gpu = first->gpu(); error = first->error(); window(); first->hide(); }; first->show(); first->start();
    }
    return app.exec();
}
#endif
