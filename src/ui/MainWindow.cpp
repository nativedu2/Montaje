#include "MainWindow.h"
#include "AiBridge.h"
#include "Dialogs.h"
#include "EffectControls.h"
#include "EffectsPanel.h"
#include "Mixer.h"
#include "Monitor.h"
#include "Player.h"
#include "ProjectPanel.h"
#include "Theme.h"
#include "core/Edit.h"
#include "engine/Package.h"
#include "media/Media.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTextBrowser>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <cmath>

namespace mj {

using namespace edit;

MainWindow::MainWindow() {
    doc_ = new Doc(this);
    program_ = new Player(this);
    source_ = new Player(this);
    setDockNestingEnabled(true);
    setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowNestedDocks | QMainWindow::AllowTabbedDocks | QMainWindow::GroupedDragging);
    setTabPosition(Qt::AllDockWidgetAreas, QTabWidget::North);
    resize(1600, 960);
    buildDocks();
    buildMenus();
    buildToolbar();
    statusLabel_ = new QLabel;
    statusBar()->addWidget(statusLabel_, 1);

    refresh_.setSingleShot(true);
    refresh_.setInterval(25);
    connect(&refresh_, &QTimer::timeout, this, &MainWindow::refreshProgram);
    connect(doc_, &Doc::changed, this, [this] { refresh_.start(); });
    connect(doc_, &Doc::sequenceSwitched, this, [this] {
        program_->stop();
        refresh_.start();
        timeline_->canvas()->zoomToFit();
    });
    connect(doc_, &Doc::playheadMoved, this, [this](long long f) {
        if (!program_->playing()) program_->show(f);
        auto s = doc_->seq();
        if (s) programMon_->setPosition(f, std::max(1LL, s->duration()));
    });
    connect(doc_, &Doc::dirtyChanged, this, &MainWindow::updateTitle);
    connect(doc_, &Doc::undoChanged, this, [this] {
        undo_->setEnabled(doc_->canUndo());
        redo_->setEnabled(doc_->canRedo());
        undo_->setText(doc_->canUndo() ? "Deshacer " + doc_->undoName() : "Deshacer");
        redo_->setText(doc_->canRedo() ? "Rehacer " + doc_->redoName() : "Rehacer");
    });
    connect(program_, &Player::frameShown, this, [this](const QImage &img, long long) { programMon_->screen()->setImage(img); });
    connect(program_, &Player::positionChanged, this, [this](long long f) {
        doc_->setPlayhead(f);
        timeline_->canvas()->ensurePlayheadVisible(true);
    });
    connect(program_, &Player::stopped, this, [this] {
        programMon_->setPlaying(false);
        shuttleSpeed_ = 0;
    });
    connect(program_, &Player::cacheChanged, timeline_->canvas(), qOverload<>(&QWidget::update));
    connect(source_, &Player::frameShown, this, [this](const QImage &img, long long) { sourceMon_->screen()->setImage(img); });
    connect(source_, &Player::positionChanged, this, [this](long long f) {
        sourceFrame_ = f;
        if (sourceProject_ && sourceProject_->sequence()) sourceMon_->setPosition(f, std::max(1LL, sourceProject_->sequence()->duration()));
    });
    connect(source_, &Player::stopped, this, [this] { sourceMon_->setPlaying(false); });
    timeline_->canvas()->setPlayer(program_);

    meters_.setInterval(33);
    connect(&meters_, &QTimer::timeout, this, [this] {
        auto m = program_->meters();
        mixer_->setMeters(m);
        auto it = m.find("master");
        meter_->setLevels(it != m.end() ? it->second.first : 0, it != m.end() ? it->second.second : 0);
    });
    meters_.start();
    autosave_.setInterval(3 * 60 * 1000);
    connect(&autosave_, &QTimer::timeout, this, &MainWindow::autosave);
    autosave_.start();

    QSettings st;
    if (!restoreGeometry(st.value("win/geometry").toByteArray())) resize(1600, 960);
    workspace("Edición");
    restoreState(st.value("win/state").toByteArray(), 2);
    // Test hook: MONTAJE_TEST_FRAME=n puts the playhead there and selects the clip under it.
    if (qEnvironmentVariableIsSet("MONTAJE_TEST_FRAME"))
        QTimer::singleShot(800, this, [this] {
            long long f = qEnvironmentVariableIntValue("MONTAJE_TEST_FRAME");
            doc_->setPlayhead(f);
            if (auto s = doc_->seq())
                for (auto &t : s->videoTracks)
                    if (auto c = t->clipAt(f)) doc_->setSelection({c->id});
            docks_["controls"]->raise();
            if (qEnvironmentVariableIsSet("MONTAJE_TEST_WORKSPACE")) workspace(qEnvironmentVariable("MONTAJE_TEST_WORKSPACE"));
            if (qEnvironmentVariableIsSet("MONTAJE_TEST_RAISE")) docks_[qEnvironmentVariable("MONTAJE_TEST_RAISE")]->raise();
            if (qEnvironmentVariableIsSet("MONTAJE_TEST_PLAY")) togglePlay(false);
            if (qEnvironmentVariableIsSet("MONTAJE_TEST_EDIT")) {
                // Exercise the editing paths: razor, ripple delete, undo, redo, a gesture.
                auto s = doc_->seq();
                auto c = s->videoTracks[0]->clipAt(doc_->playhead());
                doc_->edit("t", [&] { razorLinked(*doc_->seq(), c->id, c->start + c->duration / 2); });
                doc_->undo();
                doc_->redo();
                doc_->beginGesture("g");
                doc_->updateGesture([&] { moveClips(*doc_->seq(), {doc_->seq()->videoTracks[0]->clips[3]->id}, 7); });
                doc_->updateGesture([&] { moveClips(*doc_->seq(), {doc_->seq()->videoTracks[0]->clips[3]->id}, 12); });
                doc_->endGesture();
                handle("speed_test");
            }
        });
    updateTitle();
    refreshProgram();
    setAcceptDrops(true);
}

// ------------------------------------------------------------------ layout
void MainWindow::buildDocks() {
    auto dock = [&](const QString &key, const QString &title, QWidget *w) {
        auto *d = new QDockWidget(title, this);
        d->setObjectName("dock_" + key);
        d->setWidget(w);
        d->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetFloatable);
        docks_[key] = d;
        return d;
    };
    sourceMon_ = new Monitor("Origen", false);
    programMon_ = new Monitor("Programa", true);
    timeline_ = new Timeline(doc_);
    project_ = new ProjectPanel(doc_);
    controls_ = new EffectControls(doc_);
    effects_ = new EffectsPanel(doc_);
    mixer_ = new Mixer(doc_);
    meter_ = new Meter(nullptr, true);
    sourceMon_->screen()->setMessage("Haz doble clic en un medio del panel Proyecto para verlo aquí,\n"
                                     "marca la entrada (I) y la salida (O) y arrástralo a la línea de tiempo.");

    // Tools: a vertical bar like Premiere's.
    auto *toolsW = new QWidget;
    auto *tl = new QVBoxLayout(toolsW);
    tl->setContentsMargins(2, 4, 2, 4);
    tl->setSpacing(1);
    tools_ = new QActionGroup(this);
    struct T {
        Tool t;
        const char *icon, *tip, *key;
    };
    for (T t : {T{Tool::Select, "select", "Herramienta Selección", "V"}, T{Tool::TrackSelect, "track_select", "Selección de pista hacia delante", "A"},
                T{Tool::Ripple, "ripple", "Edición de rizo", "B"}, T{Tool::Roll, "roll", "Edición de desplazamiento", "N"},
                T{Tool::Rate, "rate", "Ajuste de velocidad", "R"}, T{Tool::Razor, "razor", "Cuchilla", "C"},
                T{Tool::Slip, "slip", "Desplazar (contenido)", "Y"}, T{Tool::Slide, "slide", "Deslizar", "U"},
                T{Tool::Pen, "pen", "Pluma (fotogramas clave de volumen)", "P"}, T{Tool::Hand, "hand", "Mano", "H"},
                T{Tool::Zoom, "zoom", "Zoom (Alt: alejar)", "Z"}, T{Tool::Type, "type", "Texto: crea un título", "T"}}) {
        auto *a = new QAction(theme::icon(t.icon, theme::text, 20), QString("%1 (%2)").arg(t.tip, t.key), this);
        a->setCheckable(true);
        a->setShortcut(QKeySequence(t.key));
        a->setShortcutContext(Qt::WindowShortcut);
        tools_->addAction(a);
        toolActions_[t.t] = a;
        Tool tool = t.t;
        connect(a, &QAction::triggered, this, [this, tool] { setTool(tool); });
        auto *b = new QToolButton;
        b->setDefaultAction(a);
        b->setIconSize(QSize(20, 20));
        b->setAutoRaise(true);
        tl->addWidget(b);
        addAction(a);
    }
    toolActions_[Tool::Select]->setChecked(true);
    tl->addStretch();

    // AI studio panel.
    aiPanel_ = new QWidget;
    {
        auto *v = new QVBoxLayout(aiPanel_);
        auto *state = new QLabel;
        state->setWordWrap(true);
        state->setStyleSheet("color:#a0a0aa;");
        auto refreshState = [state] {
            state->setText(ai::installed() ? QString("<b style='color:#3cc25a'>IA lista</b><br>%1").arg(QDir::toNativeSeparators(ai::home()).toHtmlEscaped())
                                           : "<b style='color:#e8a33d'>La IA no está instalada</b><br>Pulsa «Instalar o reparar la IA». "
                                             "Si ya tienes Montaje (Python) con la IA, elige su carpeta en «Ubicación de la IA».");
        };
        refreshState();
        v->addWidget(state);
        auto button = [&](const QString &icon, const QString &text, const std::function<void()> &fn) {
            auto *b = new QPushButton(theme::icon(icon), text);
            b->setStyleSheet("text-align:left; padding:8px 10px;");
            connect(b, &QPushButton::clicked, this, fn);
            v->addWidget(b);
        };
        button("ai", "Crear videoclip con IA desde un paquete (.zip)…", [this] { importPackage(); });
        button("music", "Videoclip automático con una canción…", [this] { handle("videoclip"); });
        button("ai", "Animar con IA las fotos seleccionadas…", [this] { aiMenuAnimate(); });
        button("speaker", "Generar sonido para el clip seleccionado…", [this] { handle("ai_sound"); });
        v->addSpacing(10);
        button("settings", "Instalar o reparar la IA…", [] { ai::openInstaller(false); });
        button("speaker", "Instalar el sonido y la voz con IA (MMAudio, Demucs)…", [] { ai::openInstaller(true); });
        button("folder", "Ubicación de la IA…", [this, refreshState] {
            QString d = QFileDialog::getExistingDirectory(this, "Carpeta de Montaje con la IA (la que contiene runtime y models)", ai::home());
            if (!d.isEmpty()) {
                ai::setHome(d);
                refreshState();
            }
        });
        v->addStretch();
    }

    auto *dSource = dock("source", "Origen", sourceMon_);
    auto *dControls = dock("controls", "Controles de efectos", controls_);
    auto *dMixer = dock("mixer", "Mezclador de pistas de audio", mixer_);
    auto *dProgram = dock("program", "Programa", programMon_);
    auto *dProject = dock("project", "Proyecto", project_);
    auto *dEffects = dock("effects", "Efectos", effects_);
    auto *dAi = dock("ai", "Estudio IA", aiPanel_);
    auto *dTools = dock("tools", "Herramientas", toolsW);
    auto *dTimeline = dock("timeline", "Línea de tiempo", timeline_);
    auto *dMeter = dock("meter", "Audio", meter_);
    dTools->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetClosable);
    dTools->setTitleBarWidget(new QWidget);
    dMeter->setTitleBarWidget(new QWidget);
    (void)dSource, (void)dControls, (void)dMixer, (void)dProgram, (void)dProject, (void)dEffects, (void)dAi, (void)dTimeline;

    // Wiring.
    connect(project_, &ProjectPanel::request, this, &MainWindow::handle);
    connect(project_, &ProjectPanel::importFiles, this, [this](const QStringList &f, const QString &bin) { importMedia(f, bin); });
    connect(project_, &ProjectPanel::openInSource, this, &MainWindow::showSource);
    connect(project_, &ProjectPanel::openSequence, doc_, &Doc::setActiveSequence);
    connect(timeline_->canvas(), &TimelineCanvas::request, this, &MainWindow::handle);
    connect(timeline_->canvas(), &TimelineCanvas::status, this, &MainWindow::status);
    connect(timeline_->canvas(), &TimelineCanvas::openSequence, doc_, &Doc::setActiveSequence);
    connect(timeline_->canvas(), &TimelineCanvas::openInSource, this, &MainWindow::showSource);
    connect(effects_, &EffectsPanel::status, this, &MainWindow::status);
    connect(controls_, &EffectControls::status, this, &MainWindow::status);

    connect(programMon_, &Monitor::playToggled, this, [this] { togglePlay(false); });
    connect(programMon_, &Monitor::stepped, this, [this](int d) { step(d); });
    connect(programMon_, &Monitor::seek, this, [this](long long f) {
        program_->stop();
        doc_->setPlayhead(f);
    });
    connect(programMon_, &Monitor::markIn, this, [this] { markIn(false); });
    connect(programMon_, &Monitor::markOut, this, [this] { markOut(false); });
    connect(programMon_, &Monitor::goIn, this, [this] { if (auto s = doc_->seq()) doc_->setPlayhead(s->inPoint.value_or(0)); });
    connect(programMon_, &Monitor::goOut, this, [this] { if (auto s = doc_->seq()) doc_->setPlayhead(s->outPoint.value_or(std::max(0LL, s->duration() - 1))); });
    connect(programMon_, &Monitor::action, this, &MainWindow::handle);
    connect(programMon_, &Monitor::resolutionChanged, this, [this](double r) {
        program_->setScale(r);
        program_->show(doc_->playhead());
    });
    connect(programMon_, &Monitor::timecodeEntered, this, [this](const QString &t) {
        if (auto s = doc_->seq()) {
            bool ok = false;
            long long f = parseTimecode(t, s->fps(), &ok);
            if (ok) doc_->setPlayhead(f);
        }
    });
    connect(programMon_->screen(), &Screen::dropped, this, [this](const QStringList &ids) {
        // Dropping on the program monitor overwrites at the playhead, like Premiere.
        try {
            doc_->edit("Sobrescribir", [&] {
                long long at = doc_->playhead();
                for (auto &id : ids)
                    if (auto m = doc_->project()->mediaById(id)) {
                        auto made = placeMedia(*doc_->project(), *doc_->seq(), *m, at, "overwrite");
                        if (!made.empty()) at = made.front()->end();
                    }
            });
        } catch (const std::exception &e) {
            status(QString::fromUtf8(e.what()));
        }
    });
    connect(sourceMon_, &Monitor::playToggled, this, [this] { togglePlay(true); });
    connect(sourceMon_, &Monitor::stepped, this, [this](int d) {
        source_->stop();
        sourceFrame_ = std::max(0LL, sourceFrame_ + d);
        source_->show(sourceFrame_);
        if (sourceProject_ && sourceProject_->sequence()) sourceMon_->setPosition(sourceFrame_, sourceProject_->sequence()->duration());
    });
    connect(sourceMon_, &Monitor::seek, this, [this](long long f) {
        source_->stop();
        sourceFrame_ = f;
        source_->show(f);
        if (sourceProject_ && sourceProject_->sequence()) sourceMon_->setPosition(f, sourceProject_->sequence()->duration());
    });
    connect(sourceMon_, &Monitor::markIn, this, [this] { markIn(true); });
    connect(sourceMon_, &Monitor::markOut, this, [this] { markOut(true); });
    connect(sourceMon_, &Monitor::action, this, &MainWindow::handle);
    connect(sourceMon_, &Monitor::resolutionChanged, this, [this](double r) {
        source_->setScale(r);
        source_->show(sourceFrame_);
    });
    connect(sourceMon_->screen(), &Screen::dropped, this, [this](const QStringList &ids) { if (!ids.isEmpty()) showSource(ids[0]); });
}

void MainWindow::workspace(const QString &name) {
    for (auto &[k, d] : docks_) {
        removeDockWidget(d);
        d->setFloating(false);
    }
    auto D = [&](const char *k) { return docks_[k]; };
    // Top row: Source (tabbed with Effect Controls, Mixer) | Program. Bottom: Project (+Effects, AI) | Tools | Timeline | Meter.
    addDockWidget(Qt::TopDockWidgetArea, D("source"));
    addDockWidget(Qt::TopDockWidgetArea, D("program"));
    splitDockWidget(D("source"), D("program"), Qt::Horizontal);
    tabifyDockWidget(D("source"), D("controls"));
    tabifyDockWidget(D("source"), D("mixer"));
    addDockWidget(Qt::BottomDockWidgetArea, D("project"));
    splitDockWidget(D("project"), D("tools"), Qt::Horizontal);
    splitDockWidget(D("tools"), D("timeline"), Qt::Horizontal);
    splitDockWidget(D("timeline"), D("meter"), Qt::Horizontal);
    tabifyDockWidget(D("project"), D("effects"));
    tabifyDockWidget(D("project"), D("ai"));
    for (auto &[k, d] : docks_) d->show();
    // Panels in a tab group show only their tabs (no second title line), like Premiere's panel groups.
    for (auto k : {"source", "controls", "mixer", "project", "effects", "ai"})
        if (!D(k)->titleBarWidget()) D(k)->setTitleBarWidget(new QWidget);
    resizeDocks({D("source"), D("program")}, {width() * 45 / 100, width() * 55 / 100}, Qt::Horizontal);
    resizeDocks({D("project"), D("tools"), D("timeline"), D("meter")}, {width() * 24 / 100, 34, width() * 70 / 100, 56}, Qt::Horizontal);
    resizeDocks({D("program"), D("timeline")}, {height() * 52 / 100, height() * 48 / 100}, Qt::Vertical);
    D("project")->raise();
    D("source")->raise();
    if (name == "Color" || name == "Efectos") {
        D("controls")->raise();
        if (name == "Efectos") D("effects")->raise();
        resizeDocks({D("source"), D("program")}, {width() * 30 / 100, width() * 70 / 100}, Qt::Horizontal);
    } else if (name == "Audio") {
        D("mixer")->raise();
        D("effects")->raise();
    } else if (name == "IA") {
        D("ai")->raise();
    } else if (name == "Montaje") {
        D("project")->raise();
        resizeDocks({D("program"), D("timeline")}, {height() * 40 / 100, height() * 60 / 100}, Qt::Vertical);
    }
    QSettings().setValue("win/workspace", name);
}

QAction *MainWindow::act(QMenu *m, const QString &text, const QString &shortcut, const std::function<void()> &fn, const QString &icon) {
    auto *a = m->addAction(text);
    if (!shortcut.isEmpty()) a->setShortcut(QKeySequence(shortcut));
    if (!icon.isEmpty()) a->setIcon(theme::icon(icon));
    a->setShortcutContext(Qt::WindowShortcut);
    connect(a, &QAction::triggered, this, fn);
    addAction(a);
    return a;
}

void MainWindow::buildMenus() {
    auto *mb = menuBar();
    auto *file = mb->addMenu("&Archivo");
    act(file, "Nuevo proyecto", "Ctrl+Alt+N", [this] { newProject(); }, "new");
    act(file, "Nueva secuencia…", "Ctrl+N", [this] { newSequence(); }, "sequence");
    act(file, "Abrir proyecto…", "Ctrl+O", [this] { openProject(); }, "folder");
    recent_ = file->addMenu("Abrir reciente");
    connect(recent_, &QMenu::aboutToShow, this, [this] {
        recent_->clear();
        for (auto &f : QSettings().value("recent").toStringList())
            recent_->addAction(QFileInfo(f).fileName(), [this, f] { if (maybeSave()) openFile(f); })->setToolTip(f);
        if (recent_->isEmpty()) recent_->addAction("(vacío)")->setEnabled(false);
    });
    file->addSeparator();
    act(file, "Guardar", "Ctrl+S", [this] { save(); });
    act(file, "Guardar como…", "Ctrl+Shift+S", [this] { save(true); });
    file->addSeparator();
    act(file, "Importar…", "Ctrl+I", [this] { importMedia(); }, "import");
    act(file, "Importar paquete de videoclip (.zip)…", "Ctrl+Shift+I", [this] { importPackage(); }, "music");
    file->addSeparator();
    auto *exp = file->addMenu("Exportar");
    act(exp, "Medios…", "Ctrl+M", [this] { exportMedia(); }, "export");
    act(exp, "Fotograma…", "Ctrl+Shift+E", [this] { exportMedia(true); }, "camera");
    file->addSeparator();
    act(file, "Salir", "Ctrl+Q", [this] { close(); });

    auto *ed = mb->addMenu("&Edición");
    undo_ = act(ed, "Deshacer", "Ctrl+Z", [this] { doc_->undo(); }, "undo");
    redo_ = act(ed, "Rehacer", "Ctrl+Shift+Z", [this] { doc_->redo(); }, "redo");
    undo_->setEnabled(false);
    redo_->setEnabled(false);
    ed->addSeparator();
    act(ed, "Cortar", "Ctrl+X", [this] { copySelection(true); });
    act(ed, "Copiar", "Ctrl+C", [this] { copySelection(false); });
    act(ed, "Pegar", "Ctrl+V", [this] { paste(false); });
    act(ed, "Pegar insertar", "Ctrl+Shift+V", [this] { paste(true); });
    act(ed, "Pegar atributos", "Ctrl+Alt+V", [this] { handle("paste_attributes"); });
    ed->addSeparator();
    act(ed, "Borrar", "Delete", [this] { deleteSelection(false); });
    act(ed, "Borrado de rizo", "Shift+Delete", [this] { deleteSelection(true); });
    act(ed, "Duplicar", "Ctrl+Shift+/", [this] { handle("duplicate"); });
    ed->addSeparator();
    act(ed, "Seleccionar todo", "Ctrl+A", [this] {
        QSet<QString> all;
        if (auto s = doc_->seq())
            for (auto &c : s->allClips()) all.insert(c->id);
        doc_->setSelection(all);
    });
    act(ed, "Anular la selección", "Ctrl+Shift+A", [this] { doc_->setSelection({}); });

    auto *clip = mb->addMenu("&Clip");
    act(clip, "Velocidad/Duración…", "Ctrl+R", [this] { handle("speed"); });
    act(clip, "Activar/desactivar", "Shift+E", [this] { handle("toggle_enabled"); });
    act(clip, "Vincular", "Ctrl+L", [this] { handle("link"); });
    act(clip, "Desvincular", "", [this] { handle("unlink"); });
    act(clip, "Anidar…", "", [this] { handle("nest"); });
    act(clip, "Ajustar al tamaño del fotograma", "", [this] { handle("fit_frame"); });
    clip->addSeparator();
    act(clip, "Insertar (desde el origen)", ",", [this] { sourceEdit(true); });
    act(clip, "Sobrescribir (desde el origen)", ".", [this] { sourceEdit(false); });

    auto *seq = mb->addMenu("&Secuencia");
    act(seq, "Ajustes de secuencia…", "", [this] { sequenceSettings(); });
    act(seq, "Renderizar de entrada a salida", "Return", [this] {
        if (auto s = doc_->seq()) program_->renderRange(s->inPoint.value_or(0), s->outPoint.value_or(s->duration()));
        status("Renderizando a la caché de reproducción…");
    });
    act(seq, "Eliminar archivos de renderización", "", [this] { program_->clearCache(); });
    seq->addSeparator();
    act(seq, "Añadir edición", "Ctrl+K", [this] {
        try {
            doc_->edit("Añadir edición", [&] {
                auto s = doc_->seq();
                std::vector<TrackP> targets;
                QSet<QString> sel = doc_->selection();
                for (auto &t : s->tracks())
                    for (auto &c : t->clips)
                        if (sel.contains(c->id)) targets.push_back(t);
                if (targets.empty()) {
                    if (s->videoTarget < int(s->videoTracks.size())) targets.push_back(s->videoTracks[size_t(s->videoTarget)]);
                    if (s->audioTarget < int(s->audioTracks.size())) targets.push_back(s->audioTracks[size_t(s->audioTarget)]);
                }
                addEdit(*s, doc_->playhead(), &targets);
            });
        } catch (const std::exception &e) {
            status(QString::fromUtf8(e.what()));
        }
    });
    act(seq, "Añadir edición a todas las pistas", "Ctrl+Shift+K", [this] {
        try {
            doc_->edit("Añadir edición", [&] { addEdit(*doc_->seq(), doc_->playhead()); });
        } catch (const std::exception &e) {
            status(QString::fromUtf8(e.what()));
        }
    });
    act(seq, "Recorte de rizo de la edición anterior al cabezal", "Q", [this] {
        try { doc_->edit("Recorte de rizo", [&] { rippleTrimToPlayhead(*doc_->seq(), doc_->playhead(), "head"); }); } catch (const std::exception &e) { status(e.what()); }
    });
    act(seq, "Recorte de rizo de la edición siguiente al cabezal", "W", [this] {
        try { doc_->edit("Recorte de rizo", [&] { rippleTrimToPlayhead(*doc_->seq(), doc_->playhead(), "tail"); }); } catch (const std::exception &e) { status(e.what()); }
    });
    act(seq, "Aplicar transición de vídeo", "Ctrl+D", [this] {
        try { doc_->edit("Transición de vídeo", [&] { addDefaultTransitions(*doc_->project(), *doc_->seq(), doc_->playhead(), "video", -1, QStringList(doc_->selection().begin(), doc_->selection().end())); }); }
        catch (const std::exception &e) { status(e.what()); }
    });
    act(seq, "Aplicar transición de audio", "Ctrl+Shift+D", [this] {
        try { doc_->edit("Transición de audio", [&] { addDefaultTransitions(*doc_->project(), *doc_->seq(), doc_->playhead(), "audio", -1, QStringList(doc_->selection().begin(), doc_->selection().end())); }); }
        catch (const std::exception &e) { status(e.what()); }
    });
    seq->addSeparator();
    act(seq, "Levantar", ";", [this] { liftExtract(false); }, "lift");
    act(seq, "Extraer", "'", [this] { liftExtract(true); }, "extract");
    seq->addSeparator();
    act(seq, "Acercar", "=", [this] { timeline_->canvas()->zoomBy(1.5); });
    act(seq, "Alejar", "-", [this] { timeline_->canvas()->zoomBy(1 / 1.5); });
    act(seq, "Ajustar a la ventana", "\\", [this] { timeline_->canvas()->zoomToFit(); });
    act(seq, "Ajustar (imán)", "S", [this] {
        auto *b = timeline_->findChild<QToolButton *>("snapButton");
        if (b) b->toggle();
        status(timeline_->canvas()->snap() ? "Ajuste activado" : "Ajuste desactivado");
    });
    seq->addSeparator();
    act(seq, "Añadir pista de vídeo", "", [this] { doc_->edit("Añadir pista", [&] { addTrack(*doc_->seq(), "video"); }); });
    act(seq, "Añadir pista de audio", "", [this] { doc_->edit("Añadir pista", [&] { addTrack(*doc_->seq(), "audio"); }); });
    act(seq, "Pistas más altas", "Ctrl+=", [this] { timeline_->canvas()->setTrackHeight(timeline_->canvas()->trackHeight() + 12); });
    act(seq, "Pistas más bajas", "Ctrl+-", [this] { timeline_->canvas()->setTrackHeight(timeline_->canvas()->trackHeight() - 12); });

    auto *mk = mb->addMenu("&Marcadores");
    act(mk, "Marcar entrada", "I", [this] { markIn(false); }, "mark_in");
    act(mk, "Marcar salida", "O", [this] { markOut(false); }, "mark_out");
    act(mk, "Marcar clip", "X", [this] {
        auto s = doc_->seq();
        if (!s) return;
        for (auto &t : s->videoTracks)
            if (auto c = t->clipAt(doc_->playhead())) {
                doc_->edit("Marcar clip", [&] {
                    doc_->seq()->inPoint = c->start;
                    doc_->seq()->outPoint = c->end();
                });
                return;
            }
    });
    act(mk, "Ir a la entrada", "Shift+I", [this] { if (auto s = doc_->seq()) doc_->setPlayhead(s->inPoint.value_or(0)); });
    act(mk, "Ir a la salida", "Shift+O", [this] { if (auto s = doc_->seq()) doc_->setPlayhead(s->outPoint.value_or(s->duration())); });
    act(mk, "Borrar entrada y salida", "Ctrl+Shift+X", [this] {
        doc_->edit("Borrar entrada y salida", [&] {
            doc_->seq()->inPoint.reset();
            doc_->seq()->outPoint.reset();
        });
    });
    mk->addSeparator();
    act(mk, "Añadir marcador", "M", [this] { addMarker(); }, "marker");
    act(mk, "Ir al marcador siguiente", "Shift+M", [this] {
        auto s = doc_->seq();
        long long best = LLONG_MAX;
        for (const auto &m : s->markers) {
            long long f = (long long)m.toObject().value("frame").toDouble();
            if (f > doc_->playhead()) best = std::min(best, f);
        }
        if (best != LLONG_MAX) doc_->setPlayhead(best);
    });
    act(mk, "Ir al marcador anterior", "Ctrl+Shift+M", [this] {
        auto s = doc_->seq();
        long long best = -1;
        for (const auto &m : s->markers) {
            long long f = (long long)m.toObject().value("frame").toDouble();
            if (f < doc_->playhead()) best = std::max(best, f);
        }
        if (best >= 0) doc_->setPlayhead(best);
    });
    act(mk, "Borrar todos los marcadores", "Ctrl+Alt+Shift+M", [this] { doc_->edit("Borrar marcadores", [&] { doc_->seq()->markers = {}; }); });

    auto *gr = mb->addMenu("&Gráficos y títulos");
    act(gr, "Nuevo título", "Ctrl+T", [this] { handle("new_title"); }, "type");
    act(gr, "Mate de color", "", [this] { handle("new_color"); });
    act(gr, "Degradado", "", [this] { handle("new_gradient"); });
    act(gr, "Barras y tono", "", [this] { handle("new_bars"); });

    auto *ia = mb->addMenu("&IA");
    act(ia, "Crear videoclip con IA desde un paquete (.zip)…", "", [this] { importPackage(); }, "ai");
    act(ia, "Videoclip automático…", "Ctrl+Alt+M", [this] { handle("videoclip"); }, "music");
    act(ia, "Animar con IA las fotos seleccionadas…", "", [this] { aiMenuAnimate(); }, "ai");
    act(ia, "Generar sonido con IA para el clip seleccionado…", "", [this] { handle("ai_sound"); }, "speaker");
    ia->addSeparator();
    act(ia, "Instalar o reparar la IA…", "", [] { ai::openInstaller(false); }, "settings");
    act(ia, "Instalar el sonido y la voz con IA (MMAudio, Demucs)…", "", [] { ai::openInstaller(true); });
    act(ia, "Ubicación de la IA…", "", [this] {
        QString d = QFileDialog::getExistingDirectory(this, "Carpeta de Montaje con la IA", ai::home());
        if (!d.isEmpty()) ai::setHome(d);
    });

    auto *win = mb->addMenu("&Ventana");
    auto *ws = win->addMenu("Espacios de trabajo");
    for (auto n : {"Edición", "Montaje", "Color", "Efectos", "Audio", "IA"}) ws->addAction(n, [this, n] { workspace(n); });
    win->addSeparator();
    for (auto &[k, d] : docks_) win->addAction(d->toggleViewAction());

    auto *help = mb->addMenu("A&yuda");
    act(help, "Manual de Montaje", "F1", [this] { openHelp(); }, "help");
    act(help, "Atajos de teclado", "", [this] { shortcutsHelp(); });
    act(help, "Acerca de Montaje", "", [this] {
        QMessageBox::about(this, "Montaje",
                           "<h3>Montaje 2.0</h3><p>Editor de vídeo no lineal en C++ y Qt, con estudio de IA local.</p>"
                           "<p>Motor: FFmpeg (LGPL) · Qt 6 (LGPL). IA: ComfyUI, Wan 2.2, MMAudio y otros modelos abiertos, "
                           "descargados en tu equipo.</p>");
    });

    // Playback keys (window-wide).
    auto key = [&](const QString &k, const std::function<void()> &fn) {
        auto *a = new QAction(this);
        a->setShortcut(QKeySequence(k));
        a->setShortcutContext(Qt::WindowShortcut);
        connect(a, &QAction::triggered, this, fn);
        addAction(a);
    };
    key("Space", [this] { togglePlay(sourceMon_->hasFocus() || sourceMon_->isAncestorOf(QApplication::focusWidget())); });
    key("L", [this] { shuttle(1); });
    key("J", [this] { shuttle(-1); });
    key("K", [this] {
        program_->stop();
        shuttleSpeed_ = 0;
    });
    key("Left", [this] { step(-1); });
    key("Right", [this] { step(1); });
    key("Shift+Left", [this] { step(-5); });
    key("Shift+Right", [this] { step(5); });
    key("Up", [this] { goToEdit(-1); });
    key("Down", [this] { goToEdit(1); });
    key("Home", [this] { doc_->setPlayhead(0); });
    key("End", [this] { if (auto s = doc_->seq()) doc_->setPlayhead(s->duration()); });
}

void MainWindow::buildToolbar() {
    auto *tb = new QToolBar("Espacios de trabajo");
    tb->setObjectName("workspaceBar");
    tb->setMovable(false);
    auto *logo = new QLabel("  <b style='color:#3d9bff;font-size:11pt'>Montaje</b>  ");
    tb->addWidget(logo);
    tb->addAction(undo_);
    tb->addAction(redo_);
    undo_->setIcon(theme::icon("undo"));
    redo_->setIcon(theme::icon("redo"));
    auto *spacer = new QWidget;
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    tb->addWidget(spacer);
    auto *group = new QActionGroup(tb);
    for (auto n : {"Montaje", "Edición", "Color", "Efectos", "Audio", "IA"}) {
        auto *a = tb->addAction(n);
        a->setCheckable(true);
        a->setChecked(QString(n) == "Edición");
        group->addAction(a);
        connect(a, &QAction::triggered, this, [this, n] { workspace(n); });
    }
    auto *spacer2 = new QWidget;
    spacer2->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    tb->addWidget(spacer2);
    auto *expBtn = new QToolButton;
    expBtn->setText("Exportar");
    expBtn->setIcon(theme::icon("export"));
    expBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    connect(expBtn, &QToolButton::clicked, this, [this] { exportMedia(); });
    tb->addWidget(expBtn);
    addToolBar(Qt::TopToolBarArea, tb);
}

// ------------------------------------------------------------------ helpers
void MainWindow::status(const QString &msg) { statusBar()->showMessage(msg, 6000); }

void MainWindow::updateTitle() {
    QString name = doc_->path().isEmpty() ? "Sin título" : QFileInfo(doc_->path()).completeBaseName();
    setWindowTitle(QString("%1%2 — Montaje").arg(name, doc_->dirty() ? " *" : ""));
}

void MainWindow::refreshProgram() {
    auto s = doc_->seq();
    if (!s) return;
    program_->setSource(doc_->project()->clone(), s->id);
    programMon_->setFps(s->fps());
    programMon_->screen()->setAspect(s->width, s->height);
    programMon_->setInOut(s->inPoint, s->outPoint);
    programMon_->setPosition(doc_->playhead(), std::max(1LL, s->duration()));
    if (!program_->playing()) program_->show(doc_->playhead());
    timeline_->updateScrollbars();
}

void MainWindow::showSource(const QString &mediaId) {
    auto m = doc_->project()->mediaById(mediaId);
    if (!m) return;
    if (m->kind == "sequence") {
        doc_->setActiveSequence(m->sequenceId);
        return;
    }
    source_->stop();
    sourceMedia_ = mediaId;
    // A small project with just this medium, so the same player shows it with its sound.
    auto p = std::make_shared<Project>();
    auto cur = doc_->seq();
    auto s = std::make_shared<Sequence>(true);
    s->width = m->width > 0 ? m->width : (cur ? cur->width : 1920);
    s->height = m->height > 0 ? m->height : (cur ? cur->height : 1080);
    if (m->fps > 0) {
        double fps = m->fps;
        if (std::abs(fps - 29.97) < 0.01) s->fpsNum = 30000, s->fpsDen = 1001;
        else if (std::abs(fps - 23.976) < 0.01) s->fpsNum = 24000, s->fpsDen = 1001;
        else if (std::abs(fps - 59.94) < 0.01) s->fpsNum = 60000, s->fpsDen = 1001;
        else s->fpsNum = int(std::lround(fps)), s->fpsDen = 1;
    } else if (cur) {
        s->fpsNum = cur->fpsNum, s->fpsDen = cur->fpsDen;
    }
    auto copy = MediaItem::fromJson(m->toJson());
    copy->inPoint.reset();
    copy->outPoint.reset();
    p->media.push_back(copy);
    p->addSequence(s);
    p->activeSequence = s->id;
    try {
        placeMedia(*p, *s, *copy, 0);
    } catch (...) {
    }
    sourceProject_ = p;
    source_->setSource(p, s->id);
    sourceMon_->setFps(s->fps());
    sourceMon_->screen()->setAspect(s->width, s->height);
    sourceMon_->setTitle(m->name);
    docks_["source"]->setWindowTitle("Origen: " + m->name);
    docks_["source"]->raise();
    long long in = m->inPoint ? std::llround(*m->inPoint * s->fps()) : 0;
    sourceFrame_ = in;
    sourceMon_->setInOut(m->inPoint ? std::optional<long long>(in) : std::nullopt,
                         m->outPoint ? std::optional<long long>(std::llround(*m->outPoint * s->fps())) : std::nullopt);
    sourceMon_->setPosition(in, std::max(1LL, s->duration()));
    if (m->kind != "image" && !m->hasVideo) sourceMon_->screen()->setMessage("Audio: " + m->name);
    source_->show(in);
}

// ------------------------------------------------------------------ file
void MainWindow::newProject() {
    if (!maybeSave()) return;
    program_->stop();
    doc_->newProject();
    updateTitle();
}

void MainWindow::openProject() {
    if (!maybeSave()) return;
    QString f = QFileDialog::getOpenFileName(this, "Abrir proyecto", QSettings().value("dir/projects").toString(), "Proyectos de Montaje (*.mtj)");
    if (!f.isEmpty()) openFile(f);
}

void MainWindow::openFile(const QString &path) {
    try {
        program_->stop();
        doc_->open(path);
    } catch (const std::exception &e) {
        QMessageBox::warning(this, "Abrir", QString("No se pudo abrir %1:\n%2").arg(path, QString::fromUtf8(e.what())));
        return;
    }
    QSettings st;
    QStringList rec = st.value("recent").toStringList();
    rec.removeAll(path);
    rec.prepend(path);
    while (rec.size() > 10) rec.removeLast();
    st.setValue("recent", rec);
    st.setValue("dir/projects", QFileInfo(path).path());
    // Missing media: offer to look for them.
    int missing = 0;
    for (auto &m : doc_->project()->media)
        if (m->kind != "sequence" && !QFileInfo::exists(m->path)) ++missing;
    if (missing) status(QString("%1 medios sin conexión: clic derecho → Volver a vincular el medio").arg(missing));
    updateTitle();
    timeline_->canvas()->zoomToFit();
}

bool MainWindow::save(bool as) {
    QString path = doc_->path();
    if (as || path.isEmpty()) {
        QString dir = QSettings().value("dir/projects", QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).toString();
        path = QFileDialog::getSaveFileName(this, "Guardar proyecto", QDir(dir).absoluteFilePath("Proyecto.mtj"), "Proyectos de Montaje (*.mtj)");
        if (path.isEmpty()) return false;
        if (!path.endsWith(".mtj", Qt::CaseInsensitive)) path += ".mtj";
    }
    try {
        doc_->save(path);
    } catch (const std::exception &e) {
        QMessageBox::warning(this, "Guardar", QString::fromUtf8(e.what()));
        return false;
    }
    QSettings().setValue("dir/projects", QFileInfo(path).path());
    status("Guardado: " + path);
    updateTitle();
    return true;
}

bool MainWindow::maybeSave() {
    if (!doc_->dirty()) return true;
    auto r = QMessageBox::question(this, "Montaje", "¿Guardar los cambios del proyecto?", QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (r == QMessageBox::Cancel) return false;
    if (r == QMessageBox::Save) return save();
    return true;
}

void MainWindow::autosave() {
    if (!doc_->dirty()) return;
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/autosave";
    QDir().mkpath(dir);
    QString name = doc_->path().isEmpty() ? "sin_titulo" : QFileInfo(doc_->path()).completeBaseName();
    try {
        doc_->project()->save(dir + "/" + name + ".autosave.mtj");
    } catch (...) {
    }
}

void MainWindow::closeEvent(QCloseEvent *e) {
    if (!maybeSave()) {
        e->ignore();
        return;
    }
    program_->stop();
    source_->stop();
    QSettings st;
    st.setValue("win/geometry", saveGeometry());
    st.setValue("win/state", saveState(2));
    e->accept();
}

void MainWindow::importMedia(const QStringList &filesIn, const QString &bin) {
    QStringList files = filesIn;
    if (files.isEmpty()) {
        files = QFileDialog::getOpenFileNames(this, "Importar", QSettings().value("dir/import").toString(),
                                              "Medios (" + mediaFileFilter().join(' ') + ");;Paquete de videoclip (*.zip);;Todos (*)");
        if (files.isEmpty()) return;
        QSettings().setValue("dir/import", QFileInfo(files[0]).path());
    }
    QStringList zips, errors;
    std::vector<MediaP> made;
    for (auto &f : files) {
        if (f.endsWith(".zip", Qt::CaseInsensitive)) {
            zips << f;
            continue;
        }
        if (f.endsWith(".mtj", Qt::CaseInsensitive)) {
            if (maybeSave()) openFile(f);
            return;
        }
        if (QFileInfo(f).isDir()) {
            QDir d(f);
            for (auto &x : d.entryInfoList(QDir::Files))
                if (isMediaPath(x.filePath())) try {
                        made.push_back(probe(x.filePath(), bin.isEmpty() ? d.dirName() : bin + "/" + d.dirName()));
                    } catch (const std::exception &e) {
                        errors << x.fileName() + ": " + e.what();
                    }
            continue;
        }
        try {
            made.push_back(probe(f, bin));
        } catch (const std::exception &e) {
            errors << QFileInfo(f).fileName() + ": " + QString::fromUtf8(e.what());
        }
    }
    if (!made.empty()) {
        doc_->edit("Importar", [&] {
            for (auto &m : made) {
                if (!m->bin.isEmpty() && !doc_->project()->bins.contains(m->bin)) doc_->project()->bins << m->bin;
                doc_->project()->media.push_back(m);
            }
        });
        status(QString("%1 medios importados").arg(made.size()));
    }
    if (!errors.isEmpty()) QMessageBox::warning(this, "Importar", "No se pudieron importar:\n" + errors.join('\n'));
    for (auto &z : zips) {
        QSettings().setValue("pending_zip", z);
        importPackage();
    }
}

void MainWindow::importPackage() {
    QString zip = QSettings().value("pending_zip").toString();
    QSettings().remove("pending_zip");
    if (zip.isEmpty()) {
        zip = QFileDialog::getOpenFileName(this, "Importar paquete de videoclip", QSettings().value("dir/import").toString(),
                                           "Paquetes de videoclip (*.zip)");
        if (zip.isEmpty()) return;
        QSettings().setValue("dir/import", QFileInfo(zip).path());
    }
    // Unpacked next to the project (or in Documents/Montaje/Paquetes before the project is saved).
    QString base = doc_->path().isEmpty()
                       ? QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + "/Montaje/Paquetes"
                       : QFileInfo(doc_->path()).path() + "/Paquetes";
    MusicPackage pkg;
    try {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        pkg = loadPackage(zip, base);
        doc_->edit("Importar paquete", [&] { mj::importPackage(*doc_->project(), pkg); });
        QApplication::restoreOverrideCursor();
    } catch (const std::exception &e) {
        QApplication::restoreOverrideCursor();
        QMessageBox::warning(this, "Importar paquete", QString::fromUtf8(e.what()));
        return;
    }
    QMessageBox box(this);
    box.setWindowTitle("Paquete importado");
    box.setIcon(QMessageBox::Question);
    box.setText(QString("<b>%1</b><br>%2 planos con su foto y su prompt, y la canción.<br><br>"
                        "<b>Crear videoclip con IA</b>: monta ya el videoclip a ritmo de la canción (con las fotos mientras tanto) "
                        "y la IA convierte cada foto en un plano de vídeo con su prompt. Al terminar, el videoclip se vuelve a "
                        "montar con los planos de IA.<br><br>La generación usa tu tarjeta gráfica y puede tardar bastante: "
                        "unos minutos por plano.")
                    .arg(pkg.name.toHtmlEscaped())
                    .arg(pkg.shots.size()));
    if (!pkg.notes.isEmpty()) box.setDetailedText(pkg.notes);
    auto *aiClip = box.addButton("Crear videoclip con IA", QMessageBox::AcceptRole);
    auto *build = box.addButton("Solo montar con las fotos", QMessageBox::ActionRole);
    box.addButton("Nada por ahora", QMessageBox::RejectRole);
    box.setDefaultButton(qobject_cast<QPushButton *>(aiClip));
    box.exec();
    if (box.clickedButton() == build) {
        VideoclipDialog d(doc_, this, pkg.name);
        d.exec();
    } else if (box.clickedButton() == aiClip) {
        makeAiVideoclip(pkg.name);
    }
}

void MainWindow::makeAiVideoclip(const QString &bin) {
    // 1) The videoclip right away, with the photos moving to the beat (so there is something to see and tweak).
    try {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        bool exists = false;
        for (auto &s : doc_->project()->sequences)
            if (s->extra.value("package").toString() == bin) exists = true;
        if (!exists) {
            PackageBuildOptions o;
            o.flashOnDrops = true;
            o.name = bin;
            doc_->edit("Videoclip del paquete", [&] { buildPackageVideoclip(*doc_->project(), bin, o); });
            emit doc_->sequenceSwitched();
        }
        QApplication::restoreOverrideCursor();
    } catch (const std::exception &e) {
        QApplication::restoreOverrideCursor();
        QMessageBox::warning(this, "Videoclip", QString::fromUtf8(e.what()));
        return;
    }
    // 2) The AI shots; when they arrive the videoclip is rebuilt with them.
    if (!ai::installed()) {
        if (QMessageBox::question(this, "IA",
                                  "El videoclip ya está montado con las fotos. Para convertirlas en vídeo hace falta la IA, que no "
                                  "encuentro en este equipo.\n\n¿Abrir el instalador de la IA? Si ya tienes Montaje 1.x con la IA, "
                                  "pulsa No y elige su carpeta en IA → Ubicación de la IA; luego: clic derecho en la carpeta del "
                                  "paquete → Generar todos los planos con IA.") == QMessageBox::Yes)
            ai::openInstaller(false);
        return;
    }
    auto pkg = packageFromProject(*doc_->project(), bin);
    QStringList ids;
    for (auto &sh : pkg.shots) ids << sh.mediaId;
    AiShotsDialog d(doc_, ids, this, true);
    d.exec();
    program_->clearCache();
}

void MainWindow::exportMedia(bool still) {
    ExportDialog d(doc_, this, still);
    d.exec();
}

void MainWindow::newSequence() {
    SequenceDialog d(this, doc_->seq().get());
    if (d.exec() != QDialog::Accepted) return;
    doc_->edit("Nueva secuencia", [&] {
        auto s = std::make_shared<Sequence>(true);
        d.applyTo(*s);
        doc_->project()->addSequence(s);
        doc_->project()->activeSequence = s->id;
    });
    emit doc_->sequenceSwitched();
}

void MainWindow::sequenceSettings() {
    auto s = doc_->seq();
    if (!s) return;
    SequenceDialog d(this, s.get());
    if (d.exec() != QDialog::Accepted) return;
    doc_->edit("Ajustes de secuencia", [&] { d.applyTo(*doc_->seq()); });
    program_->clearCache();
}

// ------------------------------------------------------------------ transport
void MainWindow::togglePlay(bool source) {
    if (source && sourceProject_) {
        if (source_->playing()) source_->stop();
        else {
            source_->play(1.0, sourceFrame_);
            sourceMon_->setPlaying(true);
        }
        return;
    }
    if (program_->playing()) {
        program_->stop();
        return;
    }
    auto s = doc_->seq();
    if (!s) return;
    long long from = doc_->playhead();
    if (from >= s->duration() - 1) from = 0;
    if (loop_) program_->setLoop(true, s->inPoint.value_or(0), s->outPoint.value_or(s->duration()));
    else program_->setLoop(false);
    program_->play(1.0, from);
    programMon_->setPlaying(true);
}

void MainWindow::shuttle(int dir) {
    // J/L: each press doubles the speed in that direction (1×, 2×, 4×, 8×), like Premiere.
    if ((dir > 0 && shuttleSpeed_ < 0) || (dir < 0 && shuttleSpeed_ > 0)) shuttleSpeed_ = 0;
    shuttleSpeed_ = shuttleSpeed_ == 0 ? dir : std::clamp(shuttleSpeed_ * 2, -8, 8);
    program_->play(double(shuttleSpeed_), doc_->playhead());
    programMon_->setPlaying(true);
}

void MainWindow::step(long long d) {
    program_->stop();
    doc_->setPlayhead(std::max(0LL, doc_->playhead() + d));
}

void MainWindow::goToEdit(int dir) {
    auto s = doc_->seq();
    if (!s) return;
    auto pts = editPoints(*s);
    long long ph = doc_->playhead(), best = dir > 0 ? LLONG_MAX : -1;
    for (auto p : pts) {
        if (dir > 0 && p > ph) best = std::min(best, p);
        if (dir < 0 && p < ph) best = std::max(best, p);
    }
    if (best >= 0 && best != LLONG_MAX) {
        program_->stop();
        doc_->setPlayhead(best);
    }
}

void MainWindow::markIn(bool source) {
    if (source) {
        auto m = doc_->project()->mediaById(sourceMedia_);
        if (!m || !sourceProject_) return;
        double fps = sourceProject_->sequence()->fps();
        doc_->edit("Marcar entrada", [&] { doc_->project()->mediaById(sourceMedia_)->inPoint = sourceFrame_ / fps; });
        sourceMon_->setInOut(sourceFrame_, m->outPoint ? std::optional<long long>(std::llround(*m->outPoint * fps)) : std::nullopt);
        return;
    }
    doc_->edit("Marcar entrada", [&] { doc_->seq()->inPoint = doc_->playhead(); });
}

void MainWindow::markOut(bool source) {
    if (source) {
        auto m = doc_->project()->mediaById(sourceMedia_);
        if (!m || !sourceProject_) return;
        double fps = sourceProject_->sequence()->fps();
        doc_->edit("Marcar salida", [&] { doc_->project()->mediaById(sourceMedia_)->outPoint = (sourceFrame_ + 1) / fps; });
        sourceMon_->setInOut(m->inPoint ? std::optional<long long>(std::llround(*m->inPoint * fps)) : std::nullopt, sourceFrame_ + 1);
        return;
    }
    doc_->edit("Marcar salida", [&] { doc_->seq()->outPoint = doc_->playhead() + 1; });
}

void MainWindow::sourceEdit(bool insert) {
    auto m = doc_->project()->mediaById(sourceMedia_);
    QStringList ids = project_->selectedMedia();
    if (!m && ids.isEmpty()) {
        status("Abre un medio en el monitor de origen (doble clic en el panel Proyecto)");
        return;
    }
    if (m) ids = {m->id};
    try {
        doc_->edit(insert ? "Insertar" : "Sobrescribir", [&] {
            auto s = doc_->seq();
            // With a sequence in point, edits go there; otherwise at the playhead.
            long long at = s->inPoint.value_or(doc_->playhead());
            QSet<QString> sel;
            for (auto &id : ids)
                if (auto mm = doc_->project()->mediaById(id)) {
                    auto made = placeMedia(*doc_->project(), *s, *mm, at, insert ? "insert" : "overwrite");
                    for (auto &c : made) sel.insert(c->id);
                    if (!made.empty()) at = made.front()->end();
                }
            doc_->setSelection(sel);
            doc_->setPlayhead(at);
        });
    } catch (const std::exception &e) {
        status(QString::fromUtf8(e.what()));
    }
}

void MainWindow::liftExtract(bool extract) {
    auto s = doc_->seq();
    if (!s || !s->inPoint || !s->outPoint) {
        status("Marca la entrada (I) y la salida (O) en la secuencia");
        return;
    }
    try {
        doc_->edit(extract ? "Extraer" : "Levantar", [&] {
            auto sq = doc_->seq();
            if (extract) extractRange(*sq, *sq->inPoint, *sq->outPoint);
            else liftRange(*sq, *sq->inPoint, *sq->outPoint);
            if (extract) sq->outPoint.reset();
        });
    } catch (const std::exception &e) {
        status(QString::fromUtf8(e.what()));
    }
}

void MainWindow::deleteSelection(bool ripple) {
    if (QApplication::focusWidget() && project_->isAncestorOf(QApplication::focusWidget())) {
        handle("delete_media");
        return;
    }
    if (!doc_->selectedTransition().isEmpty()) {
        QString id = doc_->selectedTransition();
        doc_->edit("Eliminar transición", [&] { removeTransition(*doc_->seq(), id); });
        doc_->setSelectedTransition({});
        return;
    }
    QStringList ids(doc_->selection().begin(), doc_->selection().end());
    if (ids.isEmpty()) return;
    try {
        doc_->edit(ripple ? "Borrado de rizo" : "Borrar", [&] {
            if (ripple) rippleDelete(*doc_->seq(), ids);
            else deleteClips(*doc_->seq(), ids);
        });
        doc_->setSelection({});
    } catch (const std::exception &e) {
        status(QString::fromUtf8(e.what()));
    }
}

void MainWindow::copySelection(bool cut) {
    QStringList ids(doc_->selection().begin(), doc_->selection().end());
    if (ids.isEmpty()) return;
    clipboard_ = copyPayload(*doc_->seq(), ids);
    if (cut) deleteSelection(false);
    status(QString("%1 clips %2").arg(ids.size()).arg(cut ? "cortados" : "copiados"));
}

void MainWindow::paste(bool insert) {
    if (clipboard_.isEmpty()) return;
    try {
        doc_->edit(insert ? "Pegar insertar" : "Pegar", [&] {
            auto made = edit::paste(*doc_->seq(), clipboard_, doc_->playhead(), insert);
            doc_->setSelection(QSet<QString>(made.begin(), made.end()));
        });
    } catch (const std::exception &e) {
        status(QString::fromUtf8(e.what()));
    }
}

void MainWindow::addMarker() {
    auto s = doc_->seq();
    if (!s) return;
    long long f = doc_->playhead();
    doc_->edit("Añadir marcador", [&] { edit::addMarker(*doc_->seq(), f); });
}

void MainWindow::setTool(Tool t) {
    timeline_->canvas()->setTool(t);
    if (toolActions_.count(t)) toolActions_[t]->setChecked(true);
}

void MainWindow::keyPressEvent(QKeyEvent *e) { QMainWindow::keyPressEvent(e); }

// ------------------------------------------------------------------ actions from panels and menus
void MainWindow::handle(const QString &action) {
    auto s = doc_->seq();
    QStringList sel(doc_->selection().begin(), doc_->selection().end());
    auto guarded = [this](const QString &name, const std::function<void()> &fn) {
        try {
            doc_->edit(name, fn);
        } catch (const std::exception &e) {
            status(QString::fromUtf8(e.what()));
        }
    };
    auto firstClip = [&]() -> ClipP {
        for (auto &id : sel)
            if (auto c = s->find(id).second; c && c->kind == "video") return c;
        for (auto &id : sel)
            if (auto c = s->find(id).second) return c;
        return nullptr;
    };
    if (action == "import") importMedia();
    else if (action == "import_package") importPackage();
    else if (action == "import_files_at_drop") {
        QStringList files = timeline_->canvas()->property("dropFiles").toStringList();
        importMedia(files, {});
        QPoint pos = timeline_->canvas()->property("dropPos").toPoint();
        (void)pos;
    } else if (action == "new_bin") {
        bool ok = false;
        QString n = QInputDialog::getText(this, "Nueva carpeta", "Nombre:", QLineEdit::Normal, "Carpeta", &ok);
        if (ok && !n.trimmed().isEmpty()) {
            QString parent = project_->currentBin();
            QString b = parent.isEmpty() ? n.trimmed() : parent + "/" + n.trimmed();
            doc_->edit("Nueva carpeta", [&] { if (!doc_->project()->bins.contains(b)) doc_->project()->bins << b; });
        }
    } else if (action == "new_sequence") newSequence();
    else if (action == "new_title" || action == "new_color" || action == "new_gradient" || action == "new_bars") {
        QString type = action == "new_title" ? "text" : action == "new_color" ? "color_matte" : action == "new_gradient" ? "gradient" : "bars";
        guarded("Nuevo elemento", [&] {
            auto sq = doc_->seq();
            // On the first video track that is free at the playhead (above the others, like a title).
            int idx = -1;
            for (int i = 0; i < int(sq->videoTracks.size()); ++i)
                if (!sq->videoTracks[size_t(i)]->clipAt(doc_->playhead()) && !sq->videoTracks[size_t(i)]->locked) idx = i;
            if (idx < 0) {
                addTrack(*sq, "video");
                idx = int(sq->videoTracks.size()) - 1;
            }
            auto c = addGenerator(*sq, type, doc_->playhead(), std::llround(5 * sq->fps()), idx);
            if (c) doc_->setSelection({c->id});
        });
        docks_["controls"]->raise();
    } else if (action == "delete_media") {
        QStringList ids = project_->selectedMedia();
        if (ids.isEmpty()) return;
        int used = 0;
        for (auto &sq : doc_->project()->sequences)
            for (auto &c : sq->allClips())
                if (ids.contains(c->mediaId)) ++used;
        if (used && QMessageBox::question(this, "Eliminar", QString("Los medios se usan en %1 clips, que también se quitarán. ¿Seguir?").arg(used)) != QMessageBox::Yes)
            return;
        guarded("Eliminar medios", [&] {
            auto &p = *doc_->project();
            for (auto &id : ids) {
                if (auto sq = p.sequenceById(id); sq && p.sequences.size() > 1) {
                    p.sequences.erase(std::remove(p.sequences.begin(), p.sequences.end(), sq), p.sequences.end());
                    if (p.activeSequence == id) p.activeSequence = p.sequences.front()->id;
                    continue;
                }
                for (auto &sq : p.sequences) {
                    QStringList dead;
                    for (auto &c : sq->allClips())
                        if (c->mediaId == id) dead << c->id;
                    if (!dead.isEmpty()) deleteClips(*sq, dead);
                }
                p.media.erase(std::remove_if(p.media.begin(), p.media.end(), [&](const MediaP &m) { return m->id == id; }), p.media.end());
            }
        });
    } else if (action == "insert_selected") sourceEdit(true);
    else if (action == "overwrite_selected") sourceEdit(false);
    else if (action == "insert") sourceEdit(true);
    else if (action == "overwrite") sourceEdit(false);
    else if (action == "lift") liftExtract(false);
    else if (action == "extract") liftExtract(true);
    else if (action == "marker") addMarker();
    else if (action == "export_frame") exportMedia(true);
    else if (action == "loop_on") loop_ = true;
    else if (action == "loop_off") loop_ = false;
    else if (action == "sequence_from_clip") {
        QStringList ids = project_->selectedMedia();
        if (ids.isEmpty()) return;
        auto m = doc_->project()->mediaById(ids[0]);
        guarded("Nueva secuencia", [&] {
            auto sq = std::make_shared<Sequence>(true);
            sq->name = m->name;
            if (m->width > 0) sq->width = m->width & ~1, sq->height = m->height & ~1;
            if (m->fps > 0) sq->fpsNum = int(std::lround(m->fps)), sq->fpsDen = 1;
            doc_->project()->addSequence(sq);
            doc_->project()->activeSequence = sq->id;
            long long at = 0;
            for (auto &id : ids)
                if (auto mm = doc_->project()->mediaById(id)) {
                    auto made = placeMedia(*doc_->project(), *sq, *mm, at);
                    if (!made.empty()) at = made.front()->end();
                }
        });
        emit doc_->sequenceSwitched();
    } else if (action == "relink") {
        QStringList ids = project_->selectedMedia();
        if (ids.isEmpty()) return;
        auto m = doc_->project()->mediaById(ids[0]);
        QString f = QFileDialog::getOpenFileName(this, "Volver a vincular: " + m->name, QFileInfo(m->path).path());
        if (f.isEmpty()) return;
        guarded("Volver a vincular", [&] { doc_->project()->mediaById(ids[0])->path = f; });
        program_->clearCache();
    } else if (action == "cut") copySelection(true);
    else if (action == "copy") copySelection(false);
    else if (action == "paste") paste(false);
    else if (action == "paste_attributes") {
        if (clipboard_.isEmpty()) return;
        auto clips = clipboard_.value("clips").toArray();
        if (clips.isEmpty()) return;
        auto src = Clip::fromJson(clips[0].toObject().value("clip").toObject().isEmpty() ? clips[0].toObject() : clips[0].toObject().value("clip").toObject());
        guarded("Pegar atributos", [&] { pasteAttributes(*doc_->seq(), *src, sel); });
    } else if (action == "delete") deleteSelection(false);
    else if (action == "ripple_delete") deleteSelection(true);
    else if (action == "duplicate") {
        guarded("Duplicar", [&] {
            auto made = duplicateClips(*doc_->seq(), sel, 0, 0, 0);
            doc_->setSelection(QSet<QString>(made.begin(), made.end()));
        });
    } else if (action == "toggle_enabled") {
        guarded("Activar/desactivar", [&] {
            for (auto &id : sel)
                if (auto c = doc_->seq()->find(id).second) c->enabled = !c->enabled;
        });
    } else if (action == "link") guarded("Vincular", [&] { linkClips(*doc_->seq(), sel); });
    else if (action == "unlink") guarded("Desvincular", [&] { unlinkClips(*doc_->seq(), sel); });
    else if (action == "nest") {
        if (sel.isEmpty()) return;
        bool ok = false;
        QString name = QInputDialog::getText(this, "Secuencia anidada", "Nombre:", QLineEdit::Normal, "Secuencia anidada", &ok);
        if (ok) guarded("Anidar", [&] { nest(*doc_->project(), *doc_->seq(), sel, name); });
    } else if (action == "speed") {
        auto c = firstClip();
        if (!c) return;
        SpeedDialog d(this, c->speed, c->reverse, c->duration, s->fps());
        if (d.exec() != QDialog::Accepted) return;
        guarded("Velocidad/Duración", [&] {
            for (auto &id : sel) setSpeed(*doc_->project(), *doc_->seq(), id, d.speed(), d.reverse(), d.ripple());
        });
    } else if (action.startsWith("ramp:")) {
        int i = action.mid(5).toInt();
        guarded("Rampa de velocidad", [&] {
            for (auto &id : sel)
                if (auto c = doc_->seq()->find(id).second; c && c->kind == "video") setRamp(*doc_->project(), *doc_->seq(), id, RAMP_PRESETS[size_t(i)].second);
        });
    } else if (action == "ramp_clear") {
        guarded("Quitar rampa", [&] {
            for (auto &id : sel) clearRamp(*doc_->seq(), id);
        });
    } else if (action == "fit_frame") {
        guarded("Ajustar al fotograma", [&] {
            auto sq = doc_->seq();
            for (auto &id : sel)
                if (auto c = sq->find(id).second)
                    if (auto m = doc_->project()->mediaById(c->mediaId); m && c->kind == "video")
                        c->fixed("motion").p("scale").value = std::round(fitScale(m->width, m->height, *sq) * 1000) / 1000;
        });
    } else if (action == "default_transition") {
        guarded("Transición predeterminada", [&] { addDefaultTransitions(*doc_->project(), *doc_->seq(), doc_->playhead(), "both", -1, sel); });
    } else if (action.startsWith("label:")) {
        QString l = action.mid(6);
        guarded("Etiqueta", [&] {
            for (auto &id : sel)
                if (auto c = doc_->seq()->find(id).second) c->label = l.isEmpty() ? QJsonValue() : QJsonValue(l);
        });
    } else if (action == "reveal") {
        if (auto c = firstClip()) doc_->setSelectedMedia(c->mediaId), docks_["project"]->raise();
    } else if (action == "effect_controls") docks_["controls"]->raise();
    else if (action == "tool_changed") setTool(timeline_->canvas()->tool());
    else if (action == "transition_duration") {
        docks_["controls"]->raise();
    } else if (action == "videoclip") {
        VideoclipDialog d(doc_, this);
        d.exec();
    } else if (action.startsWith("package_build:")) {
        VideoclipDialog d(doc_, this, action.mid(14));
        d.exec();
    } else if (action.startsWith("package_ai:")) {
        makeAiVideoclip(action.mid(11));
    } else if (action.startsWith("package_lips:")) {
        auto pkg = packageFromProject(*doc_->project(), action.mid(13));
        QStringList ids;
        for (auto &sh : pkg.shots) ids << sh.mediaId;
        AiShotsDialog d(doc_, ids, this, false, true);
        d.exec();
        program_->clearCache();
    } else if (action == "ai_animate_selected") aiMenuAnimate(project_->selectedMedia());
    else if (action == "ai_sound") {
        auto c = firstClip();
        if (!c || c->kind != "video") {
            status("Selecciona un clip de vídeo en la línea de tiempo");
            return;
        }
        aiSoundFor(c->mediaId, c->id);
    } else if (action == "ai_sound_media") {
        auto ids = project_->selectedMedia();
        if (!ids.isEmpty()) aiSoundFor(ids[0], {});
    }
}

void MainWindow::aiMenuAnimate(const QStringList &idsIn) {
    QStringList ids = idsIn.isEmpty() ? project_->selectedMedia() : idsIn;
    if (ids.isEmpty()) {
        // The photos used by the selected clips.
        auto s = doc_->seq();
        for (auto &id : doc_->selection())
            if (auto c = s->find(id).second)
                if (auto m = doc_->project()->mediaById(c->mediaId); m && m->kind == "image" && !ids.contains(m->id)) ids << m->id;
    }
    bool any = false;
    for (auto &id : ids)
        if (auto m = doc_->project()->mediaById(id); m && m->kind == "image") any = true;
    if (!any) {
        QMessageBox::information(this, "IA", "Selecciona fotos en el panel Proyecto (o clips de fotos en la línea de tiempo).");
        return;
    }
    if (!ai::installed()) {
        if (QMessageBox::question(this, "IA", "La IA no está instalada en este equipo (o no la encuentro).\n\n"
                                              "¿Abrir el instalador? Si ya tienes Montaje (Python) con la IA, cancela y elige su carpeta en "
                                              "IA → Ubicación de la IA.") == QMessageBox::Yes)
            ai::openInstaller(false);
        return;
    }
    AiShotsDialog d(doc_, ids, this);
    d.exec();
    program_->clearCache();
}

void MainWindow::aiSoundFor(const QString &mediaId, const QString &clipId) {
    auto m = doc_->project()->mediaById(mediaId);
    if (!m || !m->hasVideo) {
        status("El sonido con IA necesita un clip de vídeo");
        return;
    }
    AiSoundDialog d(doc_, mediaId, clipId, this);
    d.exec();
}

// ------------------------------------------------------------------ help
void MainWindow::openHelp() {
    QString pdf = QCoreApplication::applicationDirPath() + "/docs/Montaje_Manual.pdf";
    if (QFileInfo::exists(pdf)) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(pdf));
        return;
    }
    QString manual = QCoreApplication::applicationDirPath() + "/docs/Manual.html";
    if (QFileInfo::exists(manual)) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(manual));
        return;
    }
    shortcutsHelp();
}

void MainWindow::shortcutsHelp() {
    auto *d = new QDialog(this);
    d->setWindowTitle("Atajos de teclado");
    d->resize(620, 640);
    auto *v = new QVBoxLayout(d);
    auto *t = new QTextBrowser;
    t->setHtml(R"(<style>td{padding:2px 10px;} th{text-align:left;color:#3d9bff;padding-top:10px;}</style><table>
<tr><th colspan=2>Reproducción</th></tr>
<tr><td>Espacio</td><td>Reproducir / detener</td></tr><tr><td>J · K · L</td><td>Atrás · pausa · adelante (pulsa varias veces para ir más rápido)</td></tr>
<tr><td>← →</td><td>Fotograma anterior / siguiente (Mayús: 5)</td></tr><tr><td>↑ ↓</td><td>Punto de edición anterior / siguiente</td></tr>
<tr><td>Inicio · Fin</td><td>Principio / final de la secuencia</td></tr>
<tr><th colspan=2>Marcas</th></tr>
<tr><td>I · O</td><td>Entrada · salida</td></tr><tr><td>Mayús+I · Mayús+O</td><td>Ir a la entrada · salida</td></tr><tr><td>X</td><td>Marcar clip</td></tr>
<tr><td>Ctrl+Mayús+X</td><td>Borrar entrada y salida</td></tr><tr><td>M</td><td>Añadir marcador</td></tr>
<tr><th colspan=2>Edición</th></tr>
<tr><td>, · .</td><td>Insertar · sobrescribir desde el origen</td></tr><tr><td>; · '</td><td>Levantar · extraer</td></tr>
<tr><td>Ctrl+K</td><td>Añadir edición (Ctrl+Mayús+K: en todas las pistas)</td></tr><tr><td>Q · W</td><td>Recorte de rizo hasta el cabezal</td></tr>
<tr><td>Supr · Mayús+Supr</td><td>Borrar · borrado de rizo</td></tr><tr><td>Ctrl+D · Ctrl+Mayús+D</td><td>Transición de vídeo · audio</td></tr>
<tr><td>Ctrl+R</td><td>Velocidad/Duración</td></tr><tr><td>Mayús+E</td><td>Activar/desactivar clip</td></tr><tr><td>Ctrl+L</td><td>Vincular</td></tr>
<tr><td>Alt+arrastrar</td><td>Duplicar clips (o mover solo una parte del par vinculado)</td></tr><tr><td>Ctrl+arrastrar</td><td>Insertar en lugar de sobrescribir</td></tr>
<tr><td>Enter</td><td>Renderizar de entrada a salida</td></tr>
<tr><th colspan=2>Herramientas</th></tr>
<tr><td>V</td><td>Selección</td></tr><tr><td>A</td><td>Selección de pista hacia delante</td></tr><tr><td>B</td><td>Edición de rizo</td></tr>
<tr><td>N</td><td>Edición de desplazamiento</td></tr><tr><td>R</td><td>Ajuste de velocidad</td></tr><tr><td>C</td><td>Cuchilla (Mayús: todas las pistas)</td></tr>
<tr><td>Y · U</td><td>Desplazar · deslizar</td></tr><tr><td>P</td><td>Pluma</td></tr><tr><td>H · Z</td><td>Mano · zoom</td></tr><tr><td>T</td><td>Texto</td></tr>
<tr><th colspan=2>Vista</th></tr>
<tr><td>= · - · \</td><td>Acercar · alejar · ajustar a la ventana</td></tr><tr><td>Alt+rueda</td><td>Zoom en la línea de tiempo</td></tr>
<tr><td>S</td><td>Ajuste (imán)</td></tr><tr><td>Ctrl+= · Ctrl+-</td><td>Pistas más altas · más bajas</td></tr>
<tr><th colspan=2>Archivo</th></tr>
<tr><td>Ctrl+I</td><td>Importar</td></tr><tr><td>Ctrl+Mayús+I</td><td>Importar paquete de videoclip (.zip)</td></tr><tr><td>Ctrl+M</td><td>Exportar</td></tr>
<tr><td>Ctrl+Alt+M</td><td>Videoclip automático</td></tr><tr><td>F1</td><td>Manual</td></tr></table>)");
    v->addWidget(t);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->show();
}

}  // namespace mj
