#pragma once

#include <QColor>
#include <QString>
#include <QTimer>
#include <QWidget>

#include "config.hpp"     // daemon configuration
#include "daemon_link.h"
#include "settings.h"     // overlay settings

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSlider;
class QTabWidget;

class MainWindow : public QWidget {
    Q_OBJECT
public:
    MainWindow(const QString &daemonConfigPath, const QString &overlayConfigPath,
               QWidget *parent = nullptr);
    QTabWidget *tabs() const { return tabs_; }
    bool apply();                          // save both files, ask the daemon to reload
    QString message() const;

private:
    // one "what should this do" row: a choice plus a key for the key choice
    struct ActionRow {
        QComboBox *action = nullptr;
        QComboBox *key = nullptr;
    };

    QWidget *buildPointerTab();
    QWidget *buildButtonsTab();
    QWidget *buildDeviceTab();
    ActionRow makeActionRow(const QStringList &choices);

    void showValues(const spotlight::Config &config, const Settings &overlay);
    bool collect(spotlight::Config *config, Settings *overlay, QString *error) const;
    void preview();
    void refreshStatus();
    void setMessage(const QString &text, bool problem = false);
    void updateLaserSwatch();

    QString daemonConfigPath_, overlayConfigPath_;
    DaemonLink daemon_;
    QTimer statusTimer_;
    QTabWidget *tabs_ = nullptr;
    QLabel *message_ = nullptr;

    // pointer
    QCheckBox *highlightOn_ = nullptr, *magnifyOn_ = nullptr, *laserOn_ = nullptr;
    QComboBox *startMode_ = nullptr;
    QSlider *radius_ = nullptr, *dim_ = nullptr, *laserSize_ = nullptr;
    QDoubleSpinBox *zoom_ = nullptr;
    QCheckBox *liveMagnify_ = nullptr;
    QPushButton *laserColorButton_ = nullptr;
    QColor laserColor_;

    // buttons
    ActionRow doubleClick_, holdNext_, holdBack_;
    QSlider *pointerSpeed_ = nullptr, *scrollSpeed_ = nullptr, *volumeSpeed_ = nullptr;
    // divisors as loaded, kept when the matching slider was not moved (the
    // slider is coarser than the file allows)
    int loadedScrollDivisor_ = 0, loadedVolumeDivisor_ = 0;
    int loadedScrollStep_ = 0, loadedVolumeStep_ = 0;

    // device
    QLabel *receiverState_ = nullptr, *remoteState_ = nullptr, *batteryState_ = nullptr;
    QSlider *vibrateLength_ = nullptr, *vibrateStrength_ = nullptr;
    QPushButton *vibrateButton_ = nullptr;
};
