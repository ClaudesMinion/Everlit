// The first start: four lines that turn from grey to a tick, then the normal window. The same page carries out an update, where everything but the files is there.
// Included by main.cpp, after its Card. The work is setup.hpp's.
#pragma once
#include "setup.hpp"
#include <QFileDialog>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <thread>

class SetupPage : public QWidget {
public:
    std::function<void()> done;
    std::function<QStringList()> choose;   // for the test; else a file window
    SetupPage(uint32_t w, uint32_t h, bool update) : w_(w), h_(h) {
        setObjectName("window"); setWindowTitle("Everlit"); setMinimumSize(620, 460); resize(660, 500);
        auto* l = new QVBoxLayout(this); l->setContentsMargins(36, 30, 36, 28); l->setSpacing(0);
        auto* top = new QHBoxLayout; top->setSpacing(12); auto* icon = new QLabel; icon->setPixmap(mark(40, devicePixelRatioF())); auto* t = new QLabel(update ? "Updating Everlit" : "Setting up Everlit"); t->setFont(face(18, QFont::Medium)); top->addWidget(icon); top->addWidget(t, 1); l->addLayout(top); l->addSpacing(22);
        auto* card = new Card; l->addWidget(card);
        static const char* const kName[4] = {"Graphics", "NVIDIA file", "Prepare", "Warm-up"};
        static const char* const kTip[4] = {"Whether this card and its driver can run the network.", "nvngx_dlssnr.dll, version 310.9.16. It comes with games that have DLSS 5. It is only read, on this computer, and never changed or sent anywhere.",
            "Takes the network out of that file and puts Everlit's own files in your home folder. No administrator rights are needed.", "Builds the shaders for this screen, so the first game starts without a wait."};
        for (int i = 0; i < 4; ++i) {
            auto* r = new QWidget; r->setProperty("step", i); r->setToolTip(QString("<qt>") + kTip[i] + "</qt>"); auto* h = new QHBoxLayout(r); h->setContentsMargins(0, 13, 0, 13); h->setSpacing(14);
            Row& x = rows_[i]; x.mark = new QLabel; x.mark->setFixedSize(20, 20); auto* n = new QLabel(kName[i]); n->setObjectName("head"); n->setFixedWidth(92); x.says = new QLabel; x.says->setObjectName("detail"); x.says->setWordWrap(true); x.says->setMinimumHeight(30);
            x.button = new QPushButton; x.button->setObjectName("flat"); x.button->setCursor(Qt::PointingHandCursor); x.button->hide();
            h->addWidget(x.mark); h->addWidget(n); h->addWidget(x.says, 1); h->addWidget(x.button); card->rows->addWidget(r); set(i, Grey, "");
            connect(x.button, &QPushButton::clicked, this, [this, i] { const auto f = rows_[i].press; if (f) f(); });
        }
        l->addStretch(1); note_ = new QLabel; note_->setObjectName("detail"); note_->setWordWrap(true); l->addWidget(note_); l->addSpacing(12);
        auto* foot = new QHBoxLayout; foot->addStretch(1); open_ = new QPushButton("Open Everlit"); open_->setObjectName("danger"); open_->setProperty("open", true); open_->setCursor(Qt::PointingHandCursor); open_->hide(); foot->addWidget(open_); l->addLayout(foot);
        connect(open_, &QPushButton::clicked, this, [this] { if (done) done(); });
        if (setup::steam_in_flatpak()) note_->setText("Your Steam is a Flatpak. It can't see Everlit in your home folder, so its games won't have it yet.");
    }
    ~SetupPage() override { stop(); }
    void start() { graphics(); }
    bool finished() const { return finished_; }
    std::string error() const { return error_; }
    std::string gpu() const { return gpu_; }

private:
    enum State { Grey, Busy, Tick, Wrong };
    struct Row { QLabel *mark, *says; QPushButton* button; std::function<void()> press; };
    Row rows_[4]; QLabel* note_; QPushButton* open_; QPointer<QProcess> run_; uint32_t w_, h_; bool finished_ = false, have_ = false; std::string gpu_, error_; fs::path dll_;

    void set(int i, State s, const QString& says, const QString& button = {}, std::function<void()> press = {}) {
        const qreal d = devicePixelRatioF(); QPixmap m(int(std::ceil(20 * d)), int(std::ceil(20 * d))); m.fill(Qt::transparent); m.setDevicePixelRatio(d); QPainter p(&m); p.setRenderHint(QPainter::Antialiasing);
        if (s == Tick) { p.setPen(QPen(QColor(0xf5, 0xf4, 0xee), 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.drawPolyline(QPolygonF({{4, 10.5}, {8.2, 14.7}, {16, 6}})); }
        else { p.setPen(Qt::NoPen); p.setBrush(s == Wrong ? QColor(0xed, 0x1c, 0x24) : s == Busy ? QColor(0xf5, 0xf4, 0xee) : QColor(0x54, 0x52, 0x4c)); p.drawEllipse(QPointF(10, 10), 4.5, 4.5); }
        p.end(); Row& r = rows_[i]; r.mark->setPixmap(m); r.mark->setProperty("state", int(s)); r.says->setText(says); r.button->setVisible(!button.isEmpty()); r.button->setText(button); r.press = std::move(press);
        if (s == Wrong) error_ = says.toStdString();
    }
    void stop() { if (run_) { run_->disconnect(this); run_->terminate(); if (!run_->waitForFinished(5000)) run_->kill(); delete run_; } }
    // Work that takes a while, beside the window; then back in it
    template <class Work, class Then> void away(Work work, Then then) {
        std::thread([self = QPointer<SetupPage>(this), work, then] { auto got = work(); QMetaObject::invokeMethod(qApp, [self, then, got] { if (self) then(got); }, Qt::QueuedConnection); }).detach();
    }
    void run(const fs::path& what, const QStringList& with, const QProcessEnvironment& in, std::function<void(QString)> line, std::function<void(int, QString)> then) {
        auto* p = new QProcess(this); run_ = p; p->setProcessEnvironment(in); auto all = std::make_shared<QString>();
        connect(p, &QProcess::readyReadStandardOutput, this, [p, line, all] { while (p->canReadLine()) { const QString l = QString::fromUtf8(p->readLine()).trimmed(); *all += l + "\n"; if (line) line(l); } });
        connect(p, &QProcess::finished, this, [this, p, then, all](int code, QProcess::ExitStatus how) { *all += QString::fromUtf8(p->readAllStandardOutput()); const QString err = QString::fromUtf8(p->readAllStandardError()); if (run_ == p) run_ = nullptr; p->deleteLater(); then(how == QProcess::NormalExit ? code : 99, code || how != QProcess::NormalExit ? *all + err : *all); });
        connect(p, &QProcess::errorOccurred, this, [this, p, then](QProcess::ProcessError e) { if (e != QProcess::FailedToStart) return; if (run_ == p) run_ = nullptr; p->deleteLater(); then(98, "It could not be started."); });
        p->start(QString::fromStdString(what.string()), with);
    }
    static QString last(const QString& s) { const QStringList l = s.split('\n', Qt::SkipEmptyParts); return l.isEmpty() ? QString("It stopped without a word.") : QString::fromStdString(setup::scrub(l.last().toStdString())); }

    void graphics() {
        set(0, Busy, "Checking…");
        run(setup::payload() / "everlit-gpu", {"check"}, QProcessEnvironment::systemEnvironment(), {}, [this](int code, QString out) {
            gpu_ = out.toStdString(); QString card, driver, problem; for (const QString& l : out.split('\n')) { if (l.startsWith("card=")) card = l.mid(5); if (l.startsWith("driver=")) driver = l.mid(7); if (l.startsWith("problem=")) problem = l.mid(8); }
            int major = 0, minor = 0; std::sscanf(driver.toStdString().c_str(), "Mesa %d.%d", &major, &minor); const bool old = major && (major < 26 || (major == 26 && minor < 3)); const QString mesa = QString("%1.%2").arg(major).arg(minor);
            const auto again = [this] { graphics(); };
            if (code == 0) { set(0, Tick, card.section(" (", 0, 0)); if (old) note_->setText("Everlit is tested with Mesa 26.3 and newer. You have " + mesa + "; it may not work."); file(); return; }
            set(0, Wrong, code >= 98 || problem == "no-vulkan" ? "Vulkan doesn't work on this computer." : problem.startsWith("feature") && old ? "Needs Mesa 26.3 or newer. You have " + mesa + "." : problem == "not-radv" && card.contains("AMD") ? "Needs Mesa's RADV driver." : "This graphics card can't run Everlit.", "Check again", again);
        });
    }
    void file() {
        set(1, Busy, "Looking through your games…"); setup::tidy(); struct Got { bool have; setup::Dll dll; };
        away([] { Got g{setup::weights_there() && setup::weights_right(), {}}; if (!g.have) g.dll = setup::find_dll(); return g; }, [this](const Got& g) {
            have_ = g.have; if (have_) { set(1, Tick, "Already taken from your game."); prepare(); return; }
            if (!g.dll.right.empty()) { found(g.dll.right); return; }
            set(1, Wrong, g.dll.other.empty() ? "Not found in your games." : "Only another version was found. Everlit needs 310.9.16.", "Choose file", [this] { pick(); });
        });
    }
    void found(const fs::path& p) { dll_ = p; fs::path in = p.parent_path(); for (fs::path q = in; q.has_relative_path(); q = q.parent_path()) if (q.parent_path().filename() == "common") in = q;   // the game's name, not a folder in it
        set(1, Tick, "Found in " + QString::fromStdString(in.filename().string()) + "."); prepare(); }
    void pick() {
        const QStringList f = choose ? choose() : QStringList(QFileDialog::getOpenFileName(this, "nvngx_dlssnr.dll, version 310.9.16", QDir::homePath(), "NVIDIA's file (nvngx_dlssnr.dll *.dll)")); if (f.isEmpty() || f[0].isEmpty()) return;
        set(1, Busy, "Checking the file…"); const fs::path p = f[0].toStdString();
        away([p] { return gamefile::sum(p) == setup::kDll; }, [this, p](bool right) { if (right) found(p); else set(1, Wrong, "That is another file or version. Everlit needs 310.9.16.", "Choose file", [this] { pick(); }); });
    }
    void prepare() {
        const auto again = [this] { prepare(); }; set(2, Busy, "Copying…");
        if (const double r = setup::room(), need = have_ ? 0.5 : setup::kRoom; r < need) { set(2, Wrong, QString("Needs %1 GB free in your home folder. You have %2.").arg(need, 0, 'f', 1).arg(r, 0, 'f', 1), "Try again", again); return; }
        away([] { return setup::place(); }, [this, again](const std::string& wrong) {
            if (!wrong.empty()) { set(2, Wrong, QString::fromStdString(setup::scrub(wrong)), "Try again", again); return; }
            if (have_) { set(2, Tick, "Done."); warm(); return; }
            set(2, Busy, "Reading the file…"); const fs::path in = setup::payload(); auto e = QProcessEnvironment::systemEnvironment(); e.insert("PATH", QString::fromStdString((in / "python/bin").string()) + ":" + e.value("PATH", "/usr/bin:/bin")); e.insert("PYTHONHOME", QString::fromStdString((in / "python").string())); e.remove("PYTHONPATH");
            const auto s = [](const fs::path& p) { return QString::fromStdString(p.string()); };
            run("/usr/bin/env", {"bash", s(in / "kit/weights.sh"), s(dll_), s(setup::weights()), s(in / "kit"), s(in / "root/dlssnr-amd")}, e,
                [this](const QString& l) { if (l.startsWith("step 2")) set(2, Busy, "Making the network, about half a minute…"); else if (l.startsWith("step 4")) set(2, Busy, "Checking it…"); },
                [this, again](int code, const QString& out) { if (code == 0 && setup::weights_there()) { set(2, Tick, "Done."); warm(); } else set(2, Wrong, setup::room() < 0.2 ? QString("The disk is full.") : last(out), "Try again", again); });
        });
    }
    void warm() {
        set(3, Busy, "Building shaders, up to a minute…");
        run(setup::payload() / "everlit-gpu", {"warm", QString("%1x%2").arg(w_ ? w_ : 1920).arg(h_ ? h_ : 1080)}, QProcessEnvironment::systemEnvironment(), {}, [this](int code, const QString& out) {
            set(3, Tick, code == 0 ? "Done." : "Skipped. The first game takes a minute longer."); if (code) error_ = "warm-up: " + last(out).toStdString(); finished_ = true; open_->show(); open_->setFocus();
        });
    }
};
