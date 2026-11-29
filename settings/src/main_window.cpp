#include "main_window.h"

#include <algorithm>
#include <cmath>
#include <functional>

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QSlider>
#include <QStandardPaths>
#include <QTabWidget>
#include <QVBoxLayout>

#include "uinput.hpp"   // key names

using spotlight::HoldAction;

namespace {

// Sliders show speed (higher = faster); the files store a divisor.
constexpr int kScrollBase = 300;    // step 5 -> divisor 60, the default
constexpr int kVolumeBase = 750;    // step 5 -> divisor 150, the default
int stepFor(int base, int divisor) {
    return std::clamp(static_cast<int>(std::lround(double(base) / std::max(divisor, 1))), 1, 20);
}

// A slider with its current value written next to it.
QWidget *withValue(QSlider *slider, const std::function<QString(int)> &format) {
    auto *row = new QWidget;
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *value = new QLabel(format(slider->value()));
    value->setMinimumWidth(value->fontMetrics().horizontalAdvance(QStringLiteral("000 px ")));
    layout->addWidget(slider, 1);
    layout->addWidget(value);
    QObject::connect(slider, &QSlider::valueChanged, value,
                     [value, format](int v) { value->setText(format(v)); });
    return row;
}

QSlider *slider(int minimum, int maximum, int value) {
    auto *s = new QSlider(Qt::Horizontal);
    s->setRange(minimum, maximum);
    s->setValue(value);
    return s;
}

QLabel *hint(const QString &text) {
    auto *label = new QLabel(text);
    label->setWordWrap(true);
    QFont font = label->font();
    font.setPointSizeF(font.pointSizeF() * 0.9);
    label->setFont(font);
    // secondary text: the theme's text colour, toned down but still readable
    QPalette palette = label->palette();
    QColor colour = palette.color(QPalette::WindowText);
    colour.setAlphaF(0.65f);
    palette.setColor(QPalette::WindowText, colour);
    label->setPalette(palette);
    return label;
}

}  // namespace

MainWindow::MainWindow(const QString &daemonConfigPath, const QString &overlayConfigPath,
                       QWidget *parent)
    : QWidget(parent), daemonConfigPath_(daemonConfigPath),
      overlayConfigPath_(overlayConfigPath), daemon_(this) {
    setWindowTitle(tr("Spotlight Remote"));

    tabs_ = new QTabWidget;
    tabs_->addTab(buildPointerTab(), tr("Pointer"));
    tabs_->addTab(buildButtonsTab(), tr("Buttons"));
    tabs_->addTab(buildDeviceTab(), tr("Device"));

    message_ = new QLabel;
    message_->setWordWrap(true);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Close |
                                         QDialogButtonBox::RestoreDefaults);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this,
            [this] { apply(); });
    connect(buttons->button(QDialogButtonBox::Close), &QPushButton::clicked, this,
            &QWidget::close);
    connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, this,
            [this] {
                showValues(spotlight::Config(), Settings());
                setMessage(tr("Defaults shown. Choose Apply to save them."));
            });

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(tabs_);
    layout->addWidget(message_);
    layout->addWidget(buttons);

    // what is on disk now; problems in the files are shown, valid keys still load
    spotlight::Config config;
    Settings overlay;
    QStringList problems;
    for (const auto &problem : config.load(daemonConfigPath_.toStdString()))
        problems << QString::fromStdString(problem);
    problems << overlay.load(overlayConfigPath_);
    showValues(config, overlay);
    if (!problems.isEmpty())
        setMessage(tr("Some saved settings were not understood and are shown as defaults:\n%1")
                       .arg(problems.join(QLatin1Char('\n'))), true);

    statusTimer_.setInterval(2000);
    connect(&statusTimer_, &QTimer::timeout, this, &MainWindow::refreshStatus);
    statusTimer_.start();
    refreshStatus();
}

// ---------------------------------------------------------------- pointer tab

QWidget *MainWindow::buildPointerTab() {
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);

    highlightOn_ = new QCheckBox(tr("Highlight"));
    magnifyOn_ = new QCheckBox(tr("Magnify"));
    laserOn_ = new QCheckBox(tr("Laser"));
    auto *modes = new QWidget;
    auto *modesLayout = new QHBoxLayout(modes);
    modesLayout->setContentsMargins(0, 0, 0, 0);
    modesLayout->addWidget(highlightOn_);
    modesLayout->addWidget(magnifyOn_);
    modesLayout->addWidget(laserOn_);
    modesLayout->addStretch(1);
    form->addRow(tr("Pointer modes:"), modes);
    form->addRow(QString(), hint(tr("Hold the top button to point. Double-click it to switch "
                                    "between the modes ticked here.")));

    startMode_ = new QComboBox;
    startMode_->addItem(tr("Highlight"), QStringLiteral("highlight"));
    startMode_->addItem(tr("Magnify"), QStringLiteral("magnify"));
    startMode_->addItem(tr("Laser"), QStringLiteral("laser"));
    form->addRow(tr("Start with:"), startMode_);

    radius_ = slider(50, 400, 150);
    form->addRow(tr("Circle size:"),
                 withValue(radius_, [](int v) { return QStringLiteral("%1 px").arg(v); }));

    dim_ = slider(10, 95, 65);
    form->addRow(tr("Highlight darkness:"),
                 withValue(dim_, [](int v) { return QStringLiteral("%1 %").arg(v); }));

    zoom_ = new QDoubleSpinBox;
    zoom_->setRange(1.1, 10.0);
    zoom_->setSingleStep(0.25);
    zoom_->setDecimals(2);
    zoom_->setSuffix(QStringLiteral(" ×"));
    form->addRow(tr("Magnifier zoom:"), zoom_);

    liveMagnify_ = new QCheckBox(tr("Keep the magnified picture live"));
    form->addRow(QString(), liveMagnify_);
    form->addRow(QString(), hint(tr("Live magnification needs KDE Plasma on Wayland. Elsewhere "
                                    "the magnifier shows a still picture.")));

    laserColorButton_ = new QPushButton;
    connect(laserColorButton_, &QPushButton::clicked, this, [this] {
        const QColor chosen = QColorDialog::getColor(laserColor_, this, tr("Laser colour"));
        if (chosen.isValid()) {
            laserColor_ = chosen;
            updateLaserSwatch();
        }
    });
    form->addRow(tr("Laser colour:"), laserColorButton_);

    laserSize_ = slider(4, 80, 16);
    form->addRow(tr("Laser size:"),
                 withValue(laserSize_, [](int v) { return QStringLiteral("%1 px").arg(v); }));

    auto *previewButton = new QPushButton(tr("Apply and Preview"));
    previewButton->setToolTip(tr("Saves the settings, then shows the starting mode at the "
                                 "mouse pointer for three seconds."));
    connect(previewButton, &QPushButton::clicked, this, &MainWindow::preview);
    auto *previewRow = new QHBoxLayout;
    previewRow->addWidget(previewButton);
    previewRow->addStretch(1);
    form->addRow(QString(), previewRow);
    return page;
}

void MainWindow::updateLaserSwatch() {
    QPixmap swatch(48, 16);
    swatch.fill(laserColor_);
    laserColorButton_->setIcon(QIcon(swatch));
    laserColorButton_->setIconSize(swatch.size());
    laserColorButton_->setText(laserColor_.name());
}

// ---------------------------------------------------------------- buttons tab

MainWindow::ActionRow MainWindow::makeActionRow(const QStringList &choices) {
    ActionRow row;
    row.action = new QComboBox;
    row.action->addItems(choices);
    row.key = new QComboBox;
    row.key->setEditable(true);
    row.key->setInsertPolicy(QComboBox::NoInsert);
    for (const auto &name : spotlight::key_names())
        row.key->addItem(QString::fromStdString(name));
    row.key->setToolTip(tr("A key name such as KEY_B, or several joined with +, "
                           "for example KEY_LEFTCTRL+KEY_L."));
    // the key box only matters for the last choice, "Press a key"
    const int keyChoice = choices.size() - 1;
    auto sync = [row, keyChoice] { row.key->setEnabled(row.action->currentIndex() == keyChoice); };
    connect(row.action, &QComboBox::currentIndexChanged, row.key, sync);
    sync();
    return row;
}

QWidget *MainWindow::buildButtonsTab() {
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);
    auto addRow = [form](const QString &label, const ActionRow &row) {
        auto *line = new QHBoxLayout;
        line->addWidget(row.action, 1);
        line->addWidget(row.key, 1);
        form->addRow(label, line);
    };

    doubleClick_ = makeActionRow({tr("Switch pointer mode"), tr("Press a key")});
    addRow(tr("Double-click top button:"), doubleClick_);

    const QStringList holds{tr("Nothing"), tr("Scroll"), tr("Volume"), tr("Press a key")};
    holdNext_ = makeActionRow(holds);
    addRow(tr("Hold Next:"), holdNext_);
    holdBack_ = makeActionRow(holds);
    addRow(tr("Hold Back:"), holdBack_);
    form->addRow(QString(), hint(tr("Scroll and Volume follow the remote as you move it up or "
                                    "down while holding. A key is pressed once when the hold "
                                    "starts; KEY_B blanks the screen in most presentation "
                                    "programs. Short presses always stay Next and Back.")));

    pointerSpeed_ = slider(3, 30, 10);
    form->addRow(tr("Pointer speed:"),
                 withValue(pointerSpeed_, [](int v) { return QStringLiteral("%1 ×").arg(v / 10.0, 0, 'f', 1); }));
    scrollSpeed_ = slider(1, 20, 5);
    form->addRow(tr("Scroll speed:"), withValue(scrollSpeed_, [](int v) { return QString::number(v); }));
    volumeSpeed_ = slider(1, 20, 5);
    form->addRow(tr("Volume speed:"), withValue(volumeSpeed_, [](int v) { return QString::number(v); }));
    return page;
}

// ----------------------------------------------------------------- device tab

QWidget *MainWindow::buildDeviceTab() {
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);

    receiverState_ = new QLabel;
    remoteState_ = new QLabel;
    batteryState_ = new QLabel;
    form->addRow(tr("Receiver:"), receiverState_);
    form->addRow(tr("Remote:"), remoteState_);
    form->addRow(tr("Battery:"), batteryState_);
    form->addRow(QString(), hint(tr("The remote sleeps when idle; press any button on it to "
                                    "wake it. The battery level is reported in coarse steps.")));

    vibrateLength_ = slider(1, 10, 3);
    form->addRow(tr("Vibration length:"),
                 withValue(vibrateLength_, [](int v) { return QString::number(v); }));
    vibrateStrength_ = slider(25, 255, 128);
    form->addRow(tr("Vibration strength:"),
                 withValue(vibrateStrength_, [](int v) { return QString::number(v); }));
    vibrateButton_ = new QPushButton(tr("Test Vibration"));
    connect(vibrateButton_, &QPushButton::clicked, this, [this] {
        daemon_.request(QStringLiteral("vibrate %1 %2").arg(vibrateLength_->value())
                            .arg(vibrateStrength_->value()),
                        [this](bool reached, const QJsonObject &reply) {
                            if (!reached)
                                setMessage(tr("The Spotlight service is not running."), true);
                            else if (!reply.value(QLatin1String("ok")).toBool())
                                setMessage(tr("Could not vibrate: %1")
                                               .arg(reply.value(QLatin1String("error")).toString()), true);
                            else
                                setMessage(QString());
                        });
    });
    auto *vibrateRow = new QHBoxLayout;
    vibrateRow->addWidget(vibrateButton_);
    vibrateRow->addStretch(1);
    form->addRow(QString(), vibrateRow);
    return page;
}

void MainWindow::refreshStatus() {
    daemon_.request(QStringLiteral("status"), [this](bool reached, const QJsonObject &reply) {
        const bool receiver = reached && reply.value(QLatin1String("receiver")).toBool();
        const bool online = reached && reply.value(QLatin1String("online")).toBool();
        receiverState_->setText(!reached ? tr("Service not running (plug in the receiver)")
                                : receiver ? tr("Connected") : tr("Not plugged in"));
        remoteState_->setText(online ? reply.value(QLatin1String("name")).toString()
                              : receiver ? tr("Asleep or out of range") : tr("—"));
        const int battery = reply.value(QLatin1String("battery")).toInt(-1);
        const int charge = reply.value(QLatin1String("battery_status")).toInt(-1);
        // status 1..4: charging states of HID++ feature 0x1000
        batteryState_->setText(!online || battery < 0 ? tr("—")
                               : charge >= 1 && charge <= 4 ? tr("%1 % (charging)").arg(battery)
                               : tr("%1 %").arg(battery));
        vibrateButton_->setEnabled(online);
    });
}

// ------------------------------------------------------------ values <-> widgets

void MainWindow::showValues(const spotlight::Config &config, const Settings &overlay) {
    highlightOn_->setChecked(overlay.modes.contains(Settings::Mode::Highlight));
    magnifyOn_->setChecked(overlay.modes.contains(Settings::Mode::Magnify));
    laserOn_->setChecked(overlay.modes.contains(Settings::Mode::Laser));
    startMode_->setCurrentIndex(std::max(0, startMode_->findData(overlay.modeName())));
    radius_->setValue(overlay.radius);
    dim_->setValue(qRound(overlay.dim * 100));
    zoom_->setValue(overlay.zoom);
    liveMagnify_->setChecked(overlay.liveMagnify);
    laserColor_ = overlay.laserColor;
    updateLaserSwatch();
    laserSize_->setValue(overlay.laserSize);

    auto setKey = [](const ActionRow &row, const std::vector<int> &keys) {
        if (!keys.empty())
            row.key->setCurrentText(QString::fromStdString(spotlight::chord_text(keys)));
        else
            row.key->setCurrentText(QStringLiteral("KEY_B"));
    };
    doubleClick_.action->setCurrentIndex(config.double_click.empty() ? 0 : 1);
    setKey(doubleClick_, config.double_click);
    auto setHold = [&](const ActionRow &row, HoldAction action, const std::vector<int> &keys) {
        row.action->setCurrentIndex(action == HoldAction::Scroll ? 1
                                    : action == HoldAction::Volume ? 2
                                    : action == HoldAction::Key ? 3 : 0);
        setKey(row, action == HoldAction::Key ? keys : std::vector<int>{});
    };
    setHold(holdNext_, config.hold_next, config.hold_next_keys);
    setHold(holdBack_, config.hold_back, config.hold_back_keys);

    pointerSpeed_->setValue(qRound(config.pointer_scale * 10));
    loadedScrollDivisor_ = config.scroll_divisor;
    loadedVolumeDivisor_ = config.volume_divisor;
    loadedScrollStep_ = stepFor(kScrollBase, config.scroll_divisor);
    loadedVolumeStep_ = stepFor(kVolumeBase, config.volume_divisor);
    scrollSpeed_->setValue(loadedScrollStep_);
    volumeSpeed_->setValue(loadedVolumeStep_);
}

bool MainWindow::collect(spotlight::Config *config, Settings *overlay, QString *error) const {
    overlay->modes.clear();
    if (highlightOn_->isChecked()) overlay->modes << Settings::Mode::Highlight;
    if (magnifyOn_->isChecked()) overlay->modes << Settings::Mode::Magnify;
    if (laserOn_->isChecked()) overlay->modes << Settings::Mode::Laser;
    if (overlay->modes.isEmpty()) {
        *error = tr("Tick at least one pointer mode.");
        return false;
    }
    overlay->setMode(startMode_->currentData().toString());
    if (!overlay->modes.contains(overlay->mode)) {
        *error = tr("\"Start with\" must be one of the ticked pointer modes.");
        return false;
    }
    overlay->radius = radius_->value();
    overlay->dim = dim_->value() / 100.0;
    overlay->zoom = zoom_->value();
    overlay->liveMagnify = liveMagnify_->isChecked();
    overlay->laserColor = laserColor_;
    overlay->laserSize = laserSize_->value();

    auto keysOf = [&](const ActionRow &row, const QString &what, std::vector<int> *keys) {
        *keys = spotlight::parse_chord(row.key->currentText().trimmed().toUpper().toStdString());
        if (keys->empty())
            *error = tr("%1: \"%2\" is not a key the remote can press.")
                         .arg(what, row.key->currentText());
        return !keys->empty();
    };
    config->double_click.clear();
    if (doubleClick_.action->currentIndex() == 1 &&
        !keysOf(doubleClick_, tr("Double-click"), &config->double_click))
        return false;
    auto hold = [&](const ActionRow &row, const QString &what, HoldAction *action,
                    std::vector<int> *keys) {
        static const HoldAction order[] = {HoldAction::None, HoldAction::Scroll,
                                           HoldAction::Volume, HoldAction::Key};
        *action = order[std::clamp(row.action->currentIndex(), 0, 3)];
        keys->clear();
        return *action != HoldAction::Key || keysOf(row, what, keys);
    };
    if (!hold(holdNext_, tr("Hold Next"), &config->hold_next, &config->hold_next_keys) ||
        !hold(holdBack_, tr("Hold Back"), &config->hold_back, &config->hold_back_keys))
        return false;

    config->pointer_scale = pointerSpeed_->value() / 10.0;
    config->scroll_divisor = scrollSpeed_->value() == loadedScrollStep_
                                 ? loadedScrollDivisor_ : kScrollBase / scrollSpeed_->value();
    config->volume_divisor = volumeSpeed_->value() == loadedVolumeStep_
                                 ? loadedVolumeDivisor_ : kVolumeBase / volumeSpeed_->value();
    return true;
}

// --------------------------------------------------------------------- actions

QString MainWindow::message() const { return message_->text(); }

void MainWindow::setMessage(const QString &text, bool problem) {
    message_->setText(text);
    QPalette palette = message_->palette();
    palette.setColor(QPalette::WindowText,
                     problem ? QColor(0xC0, 0x39, 0x2B) : this->palette().color(QPalette::WindowText));
    message_->setPalette(palette);
}

bool MainWindow::apply() {
    spotlight::Config config;
    Settings overlay;
    QString error;
    if (!collect(&config, &overlay, &error)) {
        setMessage(error, true);
        return false;
    }
    const std::string daemonError = config.save(daemonConfigPath_.toStdString());
    if (!daemonError.empty()) {
        setMessage(QString::fromStdString(daemonError), true);
        return false;
    }
    // the overlay watches its file and reloads by itself
    const QString overlayError = overlay.save(overlayConfigPath_);
    if (!overlayError.isEmpty()) {
        setMessage(overlayError, true);
        return false;
    }
    setMessage(tr("Saved."));
    daemon_.request(QStringLiteral("reload"), [this](bool reached, const QJsonObject &reply) {
        if (!reached)
            setMessage(tr("Saved. The Spotlight service is not running; the settings take "
                          "effect when the receiver is plugged in."));
        else if (!reply.value(QLatin1String("ok")).toBool())
            // a daemon from before the reload command existed
            setMessage(tr("Saved. The running Spotlight service is an older version and "
                          "cannot reload; replug the receiver to apply."), true);
        else
            setMessage(tr("Saved and applied."));
    });
    return true;
}

void MainWindow::preview() {
    if (!apply())
        return;
    QString program = QCoreApplication::applicationDirPath() + QStringLiteral("/spotlight-overlay");
    if (!QFileInfo::exists(program))
        program = QStandardPaths::findExecutable(QStringLiteral("spotlight-overlay"));
    if (program.isEmpty() ||
        !QProcess::startDetached(program, {QStringLiteral("--preview"), QStringLiteral("3"),
                                           QStringLiteral("--config"), overlayConfigPath_}))
        setMessage(tr("spotlight-overlay was not found, so there is nothing to preview with."), true);
}
