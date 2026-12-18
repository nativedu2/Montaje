#include "Dialogs.h"
#include "AiBridge.h"
#include "Theme.h"
#include "core/Edit.h"
#include "export/Exporter.h"
#include "media/Media.h"

#include <QApplication>
#include <QDateTime>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTableWidget>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <cmath>
#include <thread>

namespace mj {

// ------------------------------------------------------------------ export
ExportDialog::ExportDialog(Doc *doc, QWidget *parent, bool still) : QDialog(parent), doc_(doc) {
    setWindowTitle(still ? "Exportar fotograma" : "Exportar");
    setMinimumWidth(560);
    auto *v = new QVBoxLayout(this);
    auto *form = new QFormLayout;
    preset_ = new QComboBox;
    for (auto &p : availablePresets())
        if (!still || p.kind == "still") preset_->addItem(p.label, p.key);
    QSettings st;
    int idx = preset_->findData(st.value("export/preset", "h264").toString());
    if (idx >= 0 && !still) preset_->setCurrentIndex(idx);
    form->addRow("Formato", preset_);
    auto *outRow = new QHBoxLayout;
    out_ = new QLineEdit;
    auto *browse = new QPushButton("Examinar…");
    outRow->addWidget(out_, 1);
    outRow->addWidget(browse);
    form->addRow("Archivo", outRow);
    range_ = new QComboBox;
    range_->addItem("Secuencia entera", "all");
    range_->addItem("Entrada a salida", "inout");
    auto s = doc_->seq();
    if (s && (s->inPoint || s->outPoint)) range_->setCurrentIndex(1);
    if (!still) form->addRow("Intervalo", range_);
    size_ = new QComboBox;
    size_->addItem(QString("Igual que la secuencia (%1×%2)").arg(s ? s->width : 0).arg(s ? s->height : 0), QSize());
    for (QSize z : {QSize(3840, 2160), QSize(2560, 1440), QSize(1920, 1080), QSize(1280, 720), QSize(1080, 1920), QSize(1080, 1080), QSize(854, 480)})
        size_->addItem(QString("%1×%2").arg(z.width()).arg(z.height()), z);
    form->addRow("Tamaño", size_);
    quality_ = new QSpinBox;
    quality_->setRange(0, 51);
    quality_->setSpecialValueText("Automática (la del formato)");
    quality_->setValue(0);
    quality_->setToolTip("CRF: más bajo = mejor calidad y archivo mayor (18 = casi transparente)");
    if (!still) form->addRow("Calidad (CRF)", quality_);
    video_ = new QCheckBox("Exportar vídeo");
    audio_ = new QCheckBox("Exportar audio");
    video_->setChecked(true);
    audio_->setChecked(true);
    auto *ch = new QHBoxLayout;
    ch->addWidget(video_);
    ch->addWidget(audio_);
    ch->addStretch();
    if (!still) form->addRow("", ch);
    v->addLayout(form);
    info_ = new QLabel;
    info_->setStyleSheet("color:#8c8c96;");
    v->addWidget(info_);
    bar_ = new QProgressBar;
    bar_->setRange(0, 1000);
    bar_->setVisible(false);
    v->addWidget(bar_);
    auto *bb = new QHBoxLayout;
    bb->addStretch();
    cancel_ = new QPushButton("Cerrar");
    go_ = new QPushButton("Exportar");
    go_->setDefault(true);
    bb->addWidget(cancel_);
    bb->addWidget(go_);
    v->addLayout(bb);
    QString dir = st.value("export/dir", QStandardPaths::writableLocation(QStandardPaths::MoviesLocation)).toString();
    out_->setText(QDir(dir).absoluteFilePath(s ? s->name : "Montaje"));
    updateName();
    connect(preset_, &QComboBox::currentIndexChanged, this, &ExportDialog::updateName);
    connect(browse, &QPushButton::clicked, this, [this] {
        auto *p = presetByKey(preset_->currentData().toString());
        QString f = QFileDialog::getSaveFileName(this, "Exportar como", out_->text(), p ? QString("*.%1").arg(p->ext) : QString());
        if (!f.isEmpty()) out_->setText(f);
        updateName();
    });
    connect(go_, &QPushButton::clicked, this, &ExportDialog::start);
    connect(cancel_, &QPushButton::clicked, this, [this] {
        if (running_) stop_ = true;
        else reject();
    });
}

void ExportDialog::updateName() {
    auto *p = presetByKey(preset_->currentData().toString());
    if (!p) return;
    QFileInfo fi(out_->text());
    QString base = fi.path() + "/" + fi.completeBaseName();
    out_->setText(base + "." + p->ext);
    auto s = doc_->seq();
    if (s) info_->setText(QString("Duración: %1 · %2 fps · %3 Hz").arg(timecode(s->duration(), s->fps())).arg(s->fps()).arg(s->sampleRate));
}

void ExportDialog::start() {
    auto s = doc_->seq();
    if (!s) return;
    ExportSettings es;
    es.preset = preset_->currentData().toString();
    es.output = out_->text();
    if (range_->currentData().toString() == "all") es.start = 0, es.end = s->duration();
    QSize z = size_->currentData().toSize();
    if (z.isValid()) es.width = z.width(), es.height = z.height();
    if (quality_->value() > 0) es.crf = quality_->value();
    es.includeVideo = video_->isChecked();
    es.includeAudio = audio_->isChecked();
    es.stillFrame = doc_->playhead();
    QSettings st;
    st.setValue("export/preset", es.preset);
    st.setValue("export/dir", QFileInfo(es.output).path());
    auto snap = doc_->project()->clone();
    auto seq = snap->sequenceById(s->id);
    running_ = true;
    stop_ = false;
    go_->setEnabled(false);
    cancel_->setText("Cancelar");
    bar_->setVisible(true);
    auto *th = QThread::create([this, snap, seq, es] {
        QString result, error;
        try {
            result = runExport(
                snap, *seq, es,
                [this](double v, const QString &m) {
                    QMetaObject::invokeMethod(this, [this, v, m] {
                        bar_->setValue(int(v * 1000));
                        info_->setText(m);
                    });
                },
                [this] { return stop_.load(); });
        } catch (const std::exception &e) {
            error = QString::fromUtf8(e.what());
        }
        QMetaObject::invokeMethod(this, [this, result, error] {
            running_ = false;
            go_->setEnabled(true);
            cancel_->setText("Cerrar");
            if (!error.isEmpty()) {
                info_->setText(error);
                if (!stop_) QMessageBox::warning(this, "Exportar", error);
            } else {
                info_->setText("Terminado: " + result);
                auto r = QMessageBox::information(this, "Exportar", "Exportación terminada:\n" + result, QMessageBox::Open | QMessageBox::Ok);
                if (r == QMessageBox::Open) QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(result).path()));
                accept();
            }
        });
    });
    connect(th, &QThread::finished, th, &QObject::deleteLater);
    th->start();
}

// ------------------------------------------------------------------ sequence
SequenceDialog::SequenceDialog(QWidget *parent, const Sequence *s) : QDialog(parent) {
    setWindowTitle(s ? "Ajustes de secuencia" : "Nueva secuencia");
    auto *f = new QFormLayout(this);
    name_ = new QLineEdit(s ? s->name : "Secuencia");
    f->addRow("Nombre", name_);
    preset_ = new QComboBox;
    preset_->addItem("Personalizado", QSize());
    struct P {
        const char *n;
        int w, h;
    };
    for (P p : {P{"HD 1080p (1920×1080)", 1920, 1080}, P{"4K UHD (3840×2160)", 3840, 2160}, P{"HD 720p (1280×720)", 1280, 720},
                P{"Vertical 1080×1920 (Reels, TikTok, Shorts)", 1080, 1920}, P{"Cuadrado 1080×1080", 1080, 1080}, P{"Retrato 4:5 (1080×1350)", 1080, 1350}})
        preset_->addItem(p.n, QSize(p.w, p.h));
    f->addRow("Ajuste preestablecido", preset_);
    w_ = new QSpinBox;
    h_ = new QSpinBox;
    w_->setRange(16, 8192);
    h_->setRange(16, 8192);
    w_->setValue(s ? s->width : 1920);
    h_->setValue(s ? s->height : 1080);
    auto *wh = new QHBoxLayout;
    wh->addWidget(w_);
    wh->addWidget(new QLabel("×"));
    wh->addWidget(h_);
    f->addRow("Tamaño", wh);
    fps_ = new QComboBox;
    struct R {
        const char *n;
        int num, den;
    };
    for (R r : {R{"23,976", 24000, 1001}, R{"24", 24, 1}, R{"25", 25, 1}, R{"29,97", 30000, 1001}, R{"30", 30, 1}, R{"50", 50, 1},
                R{"59,94", 60000, 1001}, R{"60", 60, 1}})
        fps_->addItem(QString(r.n) + " fps", QSize(r.num, r.den));
    int fi = fps_->findData(QSize(s ? s->fpsNum : 25, s ? s->fpsDen : 1));
    fps_->setCurrentIndex(fi >= 0 ? fi : 2);
    f->addRow("Fotogramas por segundo", fps_);
    rate_ = new QComboBox;
    rate_->addItem("48000 Hz", 48000);
    rate_->addItem("44100 Hz", 44100);
    rate_->addItem("96000 Hz", 96000);
    rate_->setCurrentIndex(std::max(0, rate_->findData(s ? s->sampleRate : 48000)));
    f->addRow("Audio", rate_);
    connect(preset_, &QComboBox::activated, this, [this](int) {
        QSize z = preset_->currentData().toSize();
        if (z.isValid()) w_->setValue(z.width()), h_->setValue(z.height());
    });
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    f->addRow(bb);
}

void SequenceDialog::applyTo(Sequence &s) const {
    s.name = name_->text().trimmed().isEmpty() ? "Secuencia" : name_->text().trimmed();
    s.width = w_->value() & ~1;
    s.height = h_->value() & ~1;
    QSize r = fps_->currentData().toSize();
    s.fpsNum = r.width();
    s.fpsDen = r.height();
    s.sampleRate = rate_->currentData().toInt();
}

// ------------------------------------------------------------------ speed
SpeedDialog::SpeedDialog(QWidget *parent, double speed, bool reverse, long long duration, double fps) : QDialog(parent) {
    setWindowTitle("Velocidad/Duración del clip");
    auto *f = new QFormLayout(this);
    speed_ = new QDoubleSpinBox;
    speed_->setRange(1, 10000);
    speed_->setDecimals(1);
    speed_->setSuffix(" %");
    speed_->setValue(speed * 100);
    f->addRow("Velocidad", speed_);
    auto *dur = new QLabel(timecode(duration, fps));
    dur->setStyleSheet("color:#5ab4ff;");
    f->addRow("Duración actual", dur);
    connect(speed_, &QDoubleSpinBox::valueChanged, this, [dur, duration, speed, fps](double v) {
        dur->setText(timecode(std::llround(duration * speed * 100 / std::max(1.0, v)), fps));
    });
    reverse_ = new QCheckBox("Velocidad inversa");
    reverse_->setChecked(reverse);
    ripple_ = new QCheckBox("Edición de rizo: desplazar los clips siguientes");
    ripple_->setChecked(true);
    f->addRow(reverse_);
    f->addRow(ripple_);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    f->addRow(bb);
}
double SpeedDialog::speed() const { return speed_->value() / 100.0; }
bool SpeedDialog::reverse() const { return reverse_->isChecked(); }
bool SpeedDialog::ripple() const { return ripple_->isChecked(); }

// ------------------------------------------------------------------ videoclip
VideoclipDialog::VideoclipDialog(Doc *doc, QWidget *parent, const QString &packageBin) : QDialog(parent), doc_(doc), package_(packageBin) {
    setWindowTitle(packageBin.isEmpty() ? "Videoclip automático" : "Montar el videoclip: " + packageBin);
    setMinimumWidth(560);
    auto *v = new QVBoxLayout(this);
    auto *intro = new QLabel(packageBin.isEmpty()
                                 ? "Elige la canción y las escenas. Montaje analiza el ritmo y la energía de la canción y corta "
                                   "las escenas a golpe de compás: más rápido en las partes fuertes, planos largos en las tranquilas."
                                 : "Montaje analiza la canción (tempo, intro, estrofas, estribillos y cierre) y reparte los planos de "
                                   "cada escena en su parte, cortando a ritmo. Las fotos se mueven según su prompt; si ya hay vídeos de "
                                   "IA de un plano, se usan en lugar de la foto.");
    intro->setWordWrap(true);
    intro->setStyleSheet("color:#a0a0aa;");
    v->addWidget(intro);
    auto *f = new QFormLayout;
    name_ = new QLineEdit(packageBin.isEmpty() ? "Videoclip" : packageBin);
    f->addRow("Nombre de la secuencia", name_);
    song_ = new QComboBox;
    scenes_ = new QListWidget;
    scenes_->setSelectionMode(QAbstractItemView::NoSelection);
    scenes_->setMinimumHeight(140);
    for (auto &m : doc_->project()->media) {
        if (m->hasAudio && !m->hasVideo) song_->addItem(theme::icon("music"), m->name, m->id);
        if (m->hasVideo || m->kind == "image") {
            auto *it = new QListWidgetItem(theme::icon(m->kind == "image" ? "image" : "film"), m->name, scenes_);
            it->setData(Qt::UserRole, m->id);
            it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
            bool pre = doc_->project()->mediaById(m->id) && false;
            it->setCheckState(pre ? Qt::Checked : Qt::Unchecked);
        }
    }
    for (auto &m : doc_->project()->media)
        if (m->hasAudio && m->hasVideo) song_->addItem(theme::icon("film"), m->name + " (audio del vídeo)", m->id);
    if (packageBin.isEmpty()) {
        f->addRow("Canción", song_);
        f->addRow("Escenas", scenes_);
    }
    pace_ = new QComboBox;
    pace_->addItem("Muy rápido (cortes cada 2 golpes)", 2);
    pace_->addItem("Normal (cada compás)", 4);
    pace_->addItem("Pausado (cada 2 compases)", 8);
    pace_->addItem("Lento (cada 4 compases)", 16);
    pace_->setCurrentIndex(1);
    f->addRow("Ritmo de los cortes", pace_);
    order_ = new QComboBox;
    order_->addItem("En el orden de la lista", "sequence");
    order_->addItem("Aleatorio", "random");
    if (packageBin.isEmpty()) f->addRow("Orden de las escenas", order_);
    adaptive_ = new QCheckBox("Seguir la energía (más cortes en las partes fuertes)");
    adaptive_->setChecked(true);
    transitions_ = new QCheckBox("Fundidos en los cortes suaves y entre partes");
    transitions_->setChecked(true);
    zoom_ = new QCheckBox("Pulso de zoom en cada compás");
    flash_ = new QCheckBox("Destello al empezar los estribillos");
    flash_->setChecked(!packageBin.isEmpty());
    kenBurns_ = new QCheckBox("Mover la cámara sobre las fotos según su prompt");
    kenBurns_->setChecked(true);
    for (auto *c : {adaptive_, transitions_, zoom_, flash_}) f->addRow("", c);
    if (!packageBin.isEmpty()) f->addRow("", kenBurns_);
    v->addLayout(f);
    info_ = new QLabel;
    info_->setStyleSheet("color:#8c8c96;");
    info_->setWordWrap(true);
    v->addWidget(info_);
    bar_ = new QProgressBar;
    bar_->setRange(0, 100);
    bar_->setVisible(false);
    v->addWidget(bar_);
    auto *bb = new QHBoxLayout;
    bb->addStretch();
    auto *cancel = new QPushButton("Cancelar");
    go_ = new QPushButton("Montar videoclip");
    go_->setDefault(true);
    go_->setIcon(theme::icon("music", Qt::white));
    bb->addWidget(cancel);
    bb->addWidget(go_);
    v->addLayout(bb);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(go_, &QPushButton::clicked, this, &VideoclipDialog::build);
}

void VideoclipDialog::build() {
    MusicPackage pkg;
    QStringList scenes;
    QString songPath, songId;
    if (!package_.isEmpty()) {
        pkg = packageFromProject(*doc_->project(), package_);
        songPath = pkg.audio;
        songId = pkg.audioMediaId;
        if (songId.isEmpty() || pkg.shots.empty()) {
            QMessageBox::warning(this, "Videoclip", "No encuentro la canción o las fotos de este paquete en el proyecto.");
            return;
        }
    } else {
        songId = song_->currentData().toString();
        auto m = doc_->project()->mediaById(songId);
        if (!m) {
            QMessageBox::warning(this, "Videoclip", "Importa primero la canción (un archivo de audio).");
            return;
        }
        songPath = m->path;
        for (int i = 0; i < scenes_->count(); ++i)
            if (scenes_->item(i)->checkState() == Qt::Checked) scenes << scenes_->item(i)->data(Qt::UserRole).toString();
        if (scenes.isEmpty()) {
            QMessageBox::warning(this, "Videoclip", "Marca al menos una escena.");
            return;
        }
    }
    go_->setEnabled(false);
    bar_->setVisible(true);
    info_->setText("Analizando la canción…");
    auto *th = QThread::create([this, songPath, songId, scenes, pkg]() mutable {
        SongAnalysis a;
        QString error;
        try {
            a = analyseSong(songPath, [this](double v) { QMetaObject::invokeMethod(this, [this, v] { bar_->setValue(int(v * 100)); }); });
        } catch (const std::exception &e) {
            error = QString::fromUtf8(e.what());
        }
        QMetaObject::invokeMethod(this, [this, a, error, songId, scenes, pkg] {
            if (!error.isEmpty()) {
                go_->setEnabled(true);
                info_->setText(error);
                return;
            }
            try {
                doc_->edit("Videoclip automático", [&] {
                    auto &p = *doc_->project();
                    if (!package_.isEmpty()) {
                        PackageBuildOptions o;
                        o.beatsPerCut = pace_->currentData().toInt();
                        o.adaptive = adaptive_->isChecked();
                        o.transitions = transitions_->isChecked();
                        o.beatZoom = zoom_->isChecked();
                        o.flashOnDrops = flash_->isChecked();
                        o.kenBurns = kenBurns_->isChecked();
                        o.name = name_->text();
                        auto s = buildFromPackage(p, pkg, a, o);
                        s->extra["package"] = package_;
                        s->extra["package_options"] = optionsToJson(o);
                    } else {
                        MusicVideoOptions o;
                        o.beatsPerCut = pace_->currentData().toInt();
                        o.adaptive = adaptive_->isChecked();
                        o.transitions = transitions_->isChecked();
                        o.beatZoom = zoom_->isChecked();
                        o.flashOnDrops = flash_->isChecked();
                        o.order = order_->currentData().toString();
                        o.seed = QRandomGenerator::global()->generate();
                        o.name = name_->text();
                        int w = 1920, h = 1080;
                        if (auto cur = doc_->seq()) w = cur->width, h = cur->height;
                        buildMusicVideo(p, songId, scenes, a, o, w, h);
                    }
                });
            } catch (const std::exception &e) {
                go_->setEnabled(true);
                info_->setText(QString::fromUtf8(e.what()));
                return;
            }
            doc_->setActiveSequence(doc_->project()->activeSequence);
            emit doc_->sequenceSwitched();
            QMessageBox::information(this, "Videoclip",
                                     QString("Videoclip montado: %1 BPM, %2 golpes. Las partes de la canción están marcadas en la regla.")
                                         .arg(a.bpm, 0, 'f', 1).arg(a.beats.size()));
            accept();
        });
    });
    connect(th, &QThread::finished, th, &QObject::deleteLater);
    th->start();
}

// ------------------------------------------------------------------ AI shots
// A shot "sings" when its prompt talks about singing, the microphone, the voice or lip sync.
static bool singsByPrompt(const QString &prompt) {
    static const QStringList words{"micr", "canta", "cantando", "voz", "labial", "labios", "boca", "letra", "vocal"};
    QString p = prompt.toLower();
    for (auto &w : words)
        if (p.contains(w)) return true;
    return false;
}

AiShotsDialog::AiShotsDialog(Doc *doc, const QStringList &ids, QWidget *parent, bool autoStart, bool lipsOnly)
    : QDialog(parent), doc_(doc), ids_(ids), lipsOnly_(lipsOnly) {
    setWindowTitle("Generar planos con IA");
    resize(860, 560);
    auto *v = new QVBoxLayout(this);
    auto *intro = new QLabel("La IA solo crea imagen: cada foto se anima con su prompt en tu tarjeta gráfica (ComfyUI + Wan 2.2), "
                             "sin sonido. El audio del videoclip es siempre tu canción de la pista de abajo; en los planos que cantan, "
                             "la voz de la canción solo sirve de referencia para mover la boca. No se generan ni clonan voces.");
    intro->setWordWrap(true);
    intro->setStyleSheet("color:#a0a0aa;");
    v->addWidget(intro);
    auto *f = new QFormLayout;
    profile_ = new QComboBox;
    profile_->addItem("Rápida y buena (Wan 2.2 5B Turbo, 1280×704)", "rapida");
    profile_->addItem("Máxima (Wan 2.2 14B, 832×480)", "maxima");
    profile_->addItem("Normal (Wan 2.2 5B, 832×480, lenta)", "normal");
    profile_->addItem("Alta (Wan 2.2 5B, 1280×704, muy lenta)", "alta");
    f->addRow("Calidad", profile_);
    style_ = new QLineEdit;
    style_->setPlaceholderText("Estilo común opcional, p. ej. «cinematográfico, grano de película, luz cálida»");
    f->addRow("Estilo", style_);
    v->addLayout(f);
    table_ = new QTableWidget(0, 5);
    table_->setHorizontalHeaderLabels({"Plano", "Prompt", "Segundos", "Semilla", "Canta"});
    table_->horizontalHeaderItem(4)->setToolTip("Marcado: los labios de este plano se sincronizan con la voz de la canción");
    table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table_->verticalHeader()->setVisible(false);
    table_->setWordWrap(true);
    auto proj = doc_->project();
    // Longest use of each photo in a sequence: the AI shot should cover it.
    std::map<QString, double> longest;
    for (auto &s : proj->sequences)
        for (auto &t : s->videoTracks)
            for (auto &c : t->clips) longest[c->mediaId] = std::max(longest[c->mediaId], c->duration / s->fps());
    for (auto &id : ids_) {
        auto m = proj->mediaById(id);
        if (!m || m->kind != "image") continue;
        int r = table_->rowCount();
        table_->insertRow(r);
        auto *name = new QTableWidgetItem(m->extra.value("shot_id").toString().isEmpty() ? m->name : m->extra.value("shot_id").toString());
        name->setData(Qt::UserRole, id);
        name->setIcon(theme::icon("image"));
        name->setFlags(name->flags() & ~Qt::ItemIsEditable);
        table_->setItem(r, 0, name);
        table_->setItem(r, 1, new QTableWidgetItem(m->extra.value("prompt").toString()));
        double secs = std::clamp(std::max(m->extra.value("seconds").toDouble(5), longest[id]), 2.0, 12.0);
        table_->setItem(r, 2, new QTableWidgetItem(QString::number(secs, 'f', 1)));
        table_->setItem(r, 3, new QTableWidgetItem(QString::number(QRandomGenerator::global()->bounded(1, 2000000000))));
        auto *sing = new QTableWidgetItem;
        sing->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
        bool sings = m->extra.contains("sings") ? m->extra.value("sings").toBool() : singsByPrompt(m->extra.value("prompt").toString());
        sing->setCheckState(sings ? Qt::Checked : Qt::Unchecked);
        table_->setItem(r, 4, sing);
        table_->setRowHeight(r, 64);
    }
    // Package photos: a performance, so the shots play the instrument to the beat.
    bool fromPackage = false;
    for (auto &id : ids_)
        if (auto m = proj->mediaById(id); m && !m->extra.value("package").toString().isEmpty()) fromPackage = true;
    QString pkgStyle;
    for (auto &id : ids_)
        if (auto m = proj->mediaById(id))
            for (auto &x : proj->media)
                if (x->extra.value("package_role").toString() == "song" && x->extra.value("package") == m->extra.value("package") &&
                    !x->extra.value("style").toString().isEmpty())
                    pkgStyle = x->extra.value("style").toString();
    if (!pkgStyle.isEmpty())
        style_->setText(pkgStyle);
    else if (fromPackage)
        style_->setText("Actuación musical en directo, el músico toca de verdad: rasgueos y pulsaciones de la guitarra al ritmo, "
                        "dedos que cambian de acorde, respiración y balanceo natural del cuerpo con la música, cámara de videoclip");
    v->addWidget(table_, 1);
    replace_ = new QCheckBox("Poner los vídeos en el videoclip (se vuelve a montar con los planos de IA, a ritmo)");
    replace_->setChecked(true);
    v->addWidget(replace_);
    lips_ = new QCheckBox("Mover la boca al ritmo de la voz de la canción en los planos marcados como «Canta» "
                          "(la canción solo se usa como referencia; el audio no cambia)");
    lips_->setChecked(fromPackage);
    v->addWidget(lips_);
    if (lipsOnly_) {
        table_->setColumnHidden(1, true);
        table_->setColumnHidden(2, true);
        table_->setColumnHidden(3, true);
        profile_->setEnabled(false);
        style_->setEnabled(false);
        replace_->hide();
        lips_->setChecked(true);
        lips_->setEnabled(false);
        setWindowTitle("Sincronizar labios con la canción");
    }
    info_ = new QLabel(ai::installed() ? QString("IA instalada en %1").arg(QDir::toNativeSeparators(ai::home()))
                                       : "La IA no está instalada: IA → Instalar o reparar la IA.");
    info_->setStyleSheet("color:#8c8c96;");
    info_->setWordWrap(true);
    v->addWidget(info_);
    bar_ = new QProgressBar;
    bar_->setRange(0, 1000);
    bar_->setVisible(false);
    v->addWidget(bar_);
    auto *bb = new QHBoxLayout;
    bb->addStretch();
    close_ = new QPushButton("Cerrar");
    go_ = new QPushButton("Generar");
    go_->setDefault(true);
    go_->setIcon(theme::icon("ai", Qt::white));
    go_->setEnabled(ai::installed() && table_->rowCount() > 0);
    bb->addWidget(close_);
    bb->addWidget(go_);
    v->addLayout(bb);
    connect(go_, &QPushButton::clicked, this, &AiShotsDialog::run);
    if (autoStart && go_->isEnabled()) QTimer::singleShot(300, this, &AiShotsDialog::run);
    connect(close_, &QPushButton::clicked, this, [this] {
        if (job_ && job_->running()) {
            if (QMessageBox::question(this, "IA", "¿Detener la generación? Los planos ya terminados se conservan para la próxima vez.") ==
                QMessageBox::Yes)
                job_->cancel();
            return;
        }
        reject();
    });
}

void AiShotsDialog::failed(const QString &m) {
    info_->setText(m);
    go_->setEnabled(true);
    close_->setText("Cerrar");
    table_->setEnabled(true);
    if (m.contains("Demucs", Qt::CaseInsensitive) || m.contains("demucs")) {
        if (QMessageBox::question(this, "IA", m + "\n\n¿Abrir ahora el instalador de sonido y voz (unos minutos)?") == QMessageBox::Yes)
            ai::openInstaller(true);
    } else if (m != "Cancelado") {
        QMessageBox::warning(this, "IA", m);
    }
}

void AiShotsDialog::run() {
    // Remember which shots sing (also used by later rebuilds and by "Sincronizar labios" alone).
    doc_->edit("Planos que cantan", [&] {
        for (int r = 0; r < table_->rowCount(); ++r)
            if (auto m = doc_->project()->mediaById(table_->item(r, 0)->data(Qt::UserRole).toString()))
                m->extra["sings"] = table_->item(r, 4)->checkState() == Qt::Checked;
    });
    if (lipsOnly_) {
        go_->setEnabled(false);
        close_->setText("Detener");
        bar_->setVisible(true);
        runLips();
        return;
    }
    QJsonArray shots;
    for (int r = 0; r < table_->rowCount(); ++r) {
        auto m = doc_->project()->mediaById(table_->item(r, 0)->data(Qt::UserRole).toString());
        if (!m) continue;
        QJsonObject s;
        s["id"] = m->id;
        s["prompt"] = table_->item(r, 1)->text();
        s["photo"] = QDir::toNativeSeparators(m->path);
        s["seconds"] = table_->item(r, 2)->text().replace(',', '.').toDouble();
        s["seed"] = table_->item(r, 3)->text().toLongLong();
        shots.append(s);
    }
    QJsonObject job;
    job["project_id"] = doc_->project()->id;
    job["profile"] = profile_->currentData().toString();
    job["aspect"] = "16:9";
    if (auto s = doc_->seq(); s && s->height > s->width) job["aspect"] = "9:16";
    job["style"] = style_->text();
    job["shots"] = shots;
    job_ = new AiJob(this);
    go_->setEnabled(false);
    close_->setText("Detener");
    bar_->setVisible(true);
    table_->setEnabled(false);
    connect(job_, &AiJob::progress, this, [this](double v, const QString &m) {
        bar_->setValue(int(v * 1000));
        info_->setText(m);
    });
    connect(job_, &AiJob::failed, this, &AiShotsDialog::failed);
    connect(job_, &AiJob::finished, this, [this](const QJsonObject &res) {
        QJsonArray items = res.value("items").toArray();
        QStringList errors;
        QSet<QString> packages;
        try {
            doc_->edit("Planos de IA", [&] {
                auto &p = *doc_->project();
                for (const auto &iv : items) {
                    QJsonObject it = iv.toObject();
                    auto photo = p.mediaById(it.value("id").toString());
                    if (!photo) continue;
                    MediaP video;
                    try {
                        QString bin = photo->extra.value("package").toString();
                        bin = bin.isEmpty() ? QString("Planos IA") : bin + "/Planos IA";
                        if (!p.bins.contains(bin)) p.bins << bin;
                        video = probe(it.value("path").toString(), bin);
                    } catch (const std::exception &e) {
                        errors << QString::fromUtf8(e.what());
                        continue;
                    }
                    video->aiGenerated = true;
                    video->name = photo->name + " (IA)";
                    for (auto k : {"package", "shot_id", "scene", "prompt", "sings"})
                        if (photo->extra.contains(k)) video->extra[k] = photo->extra.value(k);
                    p.media.push_back(video);
                    if (!replace_->isChecked()) continue;
                    if (!photo->extra.value("package").toString().isEmpty()) packages.insert(photo->extra.value("package").toString());
                    // Same cuts, new picture: motion back to "fit", the shot slowed down only if it is shorter.
                    // (Videoclips made from a package are rebuilt below instead, so each cut takes a different
                    // moment of the AI shot.)
                    for (auto &s : p.sequences) {
                        if (!s->extra.value("package").toString().isEmpty()) continue;
                        long long len = edit::mediaLengthFrames(p, *s, video.get());
                        for (auto &t : s->videoTracks)
                            for (auto &c : t->clips) {
                                if (c->mediaId != photo->id) continue;
                                c->mediaId = video->id;
                                c->sourceIn = 0;
                                c->speed = len < c->duration ? std::max(0.5, double(len) / c->duration) : 1.0;
                                auto &mo = c->fixed("motion");
                                for (auto k : {"scale", "pos_x", "pos_y", "rotation"}) mo.p(k).keys.clear();
                                mo.p("scale").value = std::round(edit::fitScale(video->width, video->height, *s) * 1000) / 1000;
                                mo.p("pos_x").value = 0.0;
                                mo.p("pos_y").value = 0.0;
                                mo.p("rotation").value = 0.0;
                            }
                    }
                }
                // Package videoclips: rebuilt with the AI shots in place of the photos, same song structure and cuts.
                for (auto &bin : packages) {
                    QStringList seqs;
                    for (auto &s : p.sequences)
                        if (s->extra.value("package").toString() == bin) seqs << s->id;
                    for (auto &sid : seqs) {
                        auto s = p.sequenceById(sid);
                        buildPackageVideoclip(p, bin, optionsFromJson(s->extra.value("package_options").toObject()), sid);
                    }
                }
            });
        } catch (const std::exception &e) {
            errors << QString::fromUtf8(e.what());
        }
        info_->setText(QString("%1 planos generados.").arg(items.size()) + (errors.isEmpty() ? "" : " Avisos: " + errors.join("; ")));
        if (lips_->isChecked() && replace_->isChecked()) {
            runLips();
            return;
        }
        bar_->setValue(1000);
        close_->setText("Cerrar");
        QMessageBox::information(this, "IA", QString("%1 planos de IA añadidos al proyecto.").arg(items.size()));
        accept();
    });
    job_->start("cli", "shots", job);
}

void AiShotsDialog::runLips() {
    // Every clip of a package videoclip whose AI shot sings: the piece of shot it shows and the song under it.
    auto &p = *doc_->project();
    QJsonArray items;
    QString song;
    for (auto &s : p.sequences) {
        QString bin = s->extra.value("package").toString();
        if (bin.isEmpty()) continue;
        auto pkg = packageFromProject(p, bin);
        if (song.isEmpty()) song = pkg.audio;
        if (pkg.audio != song) continue;  // one song per job
        double fps = s->fps();
        // Where the song starts in the sequence (normally 0).
        double songOffset = 0;
        for (auto &t : s->audioTracks)
            for (auto &c : t->clips)
                if (c->mediaId == pkg.audioMediaId) songOffset = (c->start - c->sourceIn) / fps;
        for (auto &t : s->videoTracks)
            for (auto &c : t->clips) {
                auto m = p.mediaById(c->mediaId);
                if (!m || !m->aiGenerated || !m->hasVideo || !m->extra.value("sings").toBool() || m->extra.value("lipsync").toBool()) continue;
                QJsonObject it;
                it["id"] = s->id + ":" + c->id;
                it["video"] = QDir::toNativeSeparators(m->path);
                it["src_start"] = c->sourceFrame(0) / fps;
                it["src_seconds"] = c->duration * c->speed / fps;
                it["song_start"] = c->start / fps - songOffset;
                it["seconds"] = c->duration / fps;
                it["out"] = QDir::toNativeSeparators(ai::outputDir() + "/labios_" + c->id + "_" + QString::number(QDateTime::currentSecsSinceEpoch()) + ".mp4");
                items.append(it);
            }
    }
    if (items.isEmpty() || song.isEmpty()) {
        bar_->setValue(1000);
        close_->setText("Cerrar");
        QMessageBox::information(this, "IA", "No hay planos de IA marcados como «Canta» en el videoclip.");
        accept();
        return;
    }
    QJsonObject job;
    job["song"] = QDir::toNativeSeparators(song);
    job["items"] = items;
    info_->setText(QString("Sincronizando labios en %1 cortes…").arg(items.size()));
    bar_->setValue(0);
    job_ = new AiJob(this);
    connect(job_, &AiJob::progress, this, [this](double v, const QString &m) {
        bar_->setValue(int(v * 1000));
        info_->setText(m);
    });
    connect(job_, &AiJob::failed, this, &AiShotsDialog::failed);
    connect(job_, &AiJob::finished, this, [this](const QJsonObject &res) {
        int done = 0, silent = 0, noface = 0;
        try {
            doc_->edit("Labios sincronizados", [&] {
                auto &p2 = *doc_->project();
                for (const auto &iv : res.value("items").toArray()) {
                    QJsonObject it = iv.toObject();
                    QString skipped = it.value("skipped").toString();
                    if (skipped == "silencio") ++silent;
                    else if (!skipped.isEmpty()) ++noface;
                    if (it.value("out").toString().isEmpty()) continue;
                    QStringList key = it.value("id").toString().split(':');
                    auto s = p2.sequenceById(key.value(0));
                    auto c = s ? s->find(key.value(1)).second : nullptr;
                    if (!c) continue;
                    auto src = p2.mediaById(c->mediaId);
                    QString bin = src && !src->extra.value("package").toString().isEmpty() ? src->extra.value("package").toString() + "/Planos IA/Labios" : QString("Labios");
                    if (!p2.bins.contains(bin)) p2.bins << bin;
                    auto lip = probe(it.value("out").toString(), bin);
                    lip->aiGenerated = true;
                    lip->name = (src ? src->name : QString("Plano")) + " (labios)";
                    if (src)
                        for (auto k : {"package", "shot_id", "scene", "prompt", "sings"})
                            if (src->extra.contains(k)) lip->extra[k] = src->extra.value(k);
                    lip->extra["lipsync"] = true;
                    p2.media.push_back(lip);
                    c->mediaId = lip->id;
                    c->sourceIn = 0;
                    c->speed = 1.0;
                    c->remap.clear();
                    auto &mo = c->fixed("motion");
                    for (auto k : {"scale", "pos_x", "pos_y", "rotation"}) mo.p(k).keys.clear();
                    mo.p("scale").value = std::round(edit::fitScale(lip->width, lip->height, *s) * 1000) / 1000;
                    s->extra["lipsync"] = true;
                    ++done;
                }
            });
        } catch (const std::exception &e) {
            QMessageBox::warning(this, "IA", QString::fromUtf8(e.what()));
        }
        bar_->setValue(1000);
        close_->setText("Cerrar");
        QMessageBox::information(this, "IA",
                                 QString("Labios sincronizados con la voz en %1 cortes.%2%3")
                                     .arg(done)
                                     .arg(silent ? QString("\n%1 cortes sin voz se dejan como están.").arg(silent) : QString())
                                     .arg(noface ? QString("\nEn %1 cortes no se encontró una cara de frente.").arg(noface) : QString()));
        accept();
    });
    job_->start("worker", "sing", job);
}

// ------------------------------------------------------------------ AI sound
AiSoundDialog::AiSoundDialog(Doc *doc, const QString &mediaId, const QString &clipId, QWidget *parent)
    : QDialog(parent), doc_(doc), media_(mediaId), clip_(clipId) {
    setWindowTitle("Generar sonido con IA (MMAudio)");
    setMinimumWidth(520);
    auto *v = new QVBoxLayout(this);
    auto *intro = new QLabel("MMAudio mira el vídeo y crea el sonido que le corresponde: ambiente, pasos, lluvia, motores, "
                             "instrumentos… Describe lo que quieres oír (opcional). No genera palabras inteligibles: para diálogos "
                             "usa las voces de IA con sincronización labial.");
    intro->setWordWrap(true);
    intro->setStyleSheet("color:#a0a0aa;");
    v->addWidget(intro);
    prompt_ = new QPlainTextEdit;
    prompt_->setPlaceholderText("p. ej. «guitarra eléctrica en directo, público lejano, eco de sala»");
    prompt_->setMaximumHeight(80);
    auto m = doc_->project()->mediaById(mediaId);
    if (m) prompt_->setPlainText(m->extra.value("sound_prompt").toString());
    v->addWidget(prompt_);
    negative_ = new QLineEdit("voces, habla, música de fondo");
    auto *f = new QFormLayout;
    f->addRow("Evitar", negative_);
    v->addLayout(f);
    info_ = new QLabel(ai::installed() ? "" : "La IA no está instalada: IA → Instalar o reparar la IA.");
    info_->setStyleSheet("color:#8c8c96;");
    info_->setWordWrap(true);
    v->addWidget(info_);
    bar_ = new QProgressBar;
    bar_->setRange(0, 1000);
    bar_->setVisible(false);
    v->addWidget(bar_);
    auto *bb = new QHBoxLayout;
    bb->addStretch();
    auto *close = new QPushButton("Cerrar");
    go_ = new QPushButton("Generar sonido");
    go_->setDefault(true);
    go_->setEnabled(ai::installed());
    bb->addWidget(close);
    bb->addWidget(go_);
    v->addLayout(bb);
    connect(close, &QPushButton::clicked, this, [this] {
        if (job_ && job_->running()) job_->cancel();
        else reject();
    });
    connect(go_, &QPushButton::clicked, this, &AiSoundDialog::run);
}

void AiSoundDialog::run() {
    auto m = doc_->project()->mediaById(media_);
    if (!m) return;
    QString out = ai::outputDir() + "/sonido_" + QString::number(QDateTime::currentMSecsSinceEpoch()) + ".wav";
    QJsonObject item;
    item["video"] = QDir::toNativeSeparators(m->path);
    item["prompt"] = prompt_->toPlainText();
    item["negative"] = negative_->text();
    item["seconds"] = m->duration;
    item["seed"] = int(QRandomGenerator::global()->bounded(1, 1000000));
    item["out"] = QDir::toNativeSeparators(out);
    QJsonObject job;
    job["items"] = QJsonArray{item};
    job_ = new AiJob(this);
    go_->setEnabled(false);
    bar_->setVisible(true);
    connect(job_, &AiJob::progress, this, [this](double v, const QString &msg) {
        bar_->setValue(int(v * 1000));
        info_->setText(msg);
    });
    connect(job_, &AiJob::failed, this, [this](const QString &msg) {
        go_->setEnabled(true);
        info_->setText(msg);
        if (msg.contains("mmaudio", Qt::CaseInsensitive) || msg.contains("No module", Qt::CaseInsensitive)) {
            if (QMessageBox::question(this, "IA", "Falta MMAudio en la IA. ¿Abrir ahora su instalador (unos minutos)?") == QMessageBox::Yes)
                ai::openInstaller(true);
        } else if (msg != "Cancelado") {
            QMessageBox::warning(this, "IA", msg);
        }
    });
    connect(job_, &AiJob::finished, this, [this, out](const QJsonObject &) {
        try {
            doc_->edit("Sonido de IA", [&] {
                auto &p = *doc_->project();
                if (!p.bins.contains("Sonido IA")) p.bins << "Sonido IA";
                auto a = probe(out, "Sonido IA");
                a->aiGenerated = true;
                if (auto src = p.mediaById(media_)) {
                    a->name = src->name + " (sonido IA)";
                    src->extra["sound_prompt"] = prompt_->toPlainText();
                }
                p.media.push_back(a);
                auto s = doc_->seq();
                auto c = s ? s->find(clip_).second : nullptr;
                if (!c) return;
                // On the first audio track that is free under the clip (a new one if none).
                int ai = -1;
                for (int i = 0; i < int(s->audioTracks.size()); ++i) {
                    bool busy = false;
                    for (auto &x : s->audioTracks[size_t(i)]->clips)
                        if (x->start < c->end() && x->end() > c->start) busy = true;
                    if (!busy && !s->audioTracks[size_t(i)]->locked) {
                        ai = i;
                        break;
                    }
                }
                if (ai < 0) {
                    edit::addTrack(*s, "audio", "Sonido IA");
                    ai = int(s->audioTracks.size()) - 1;
                }
                auto made = edit::makeClipsForMedia(p, *s, *a, c->start, c->sourceIn, c->duration);
                if (made.second) {
                    made.second->speed = c->speed;
                    made.second->linkId = c->linkId.isEmpty() ? (c->linkId = newId()) : c->linkId;
                    s->audioTracks[size_t(ai)]->clips.push_back(made.second);
                    s->audioTracks[size_t(ai)]->sort();
                }
            });
        } catch (const std::exception &e) {
            QMessageBox::warning(this, "IA", QString::fromUtf8(e.what()));
            return;
        }
        accept();
    });
    job_->start("worker", "sound", job);
}

}  // namespace mj
