#ifndef CAANOO_QT_SETTINGSDIALOG_H
#define CAANOO_QT_SETTINGSDIALOG_H

#include <QDialog>

#include "EmulatorCore.h"

class QCheckBox;
class QComboBox;
class QLineEdit;
class QSpinBox;

// Runtime/emulation settings, edited in a modal dialog so the main window can
// stay a clean game gallery.  The dialog reads from and writes back into a
// LaunchOptions (the gpePath field is managed by the caller, not here).
class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    SettingsDialog(const LaunchOptions &options, QWidget *parent = nullptr);
    LaunchOptions options() const;

private:
    static int indexForData(QComboBox *box, const QString &data);

    QComboBox *m_backend = nullptr;
    QComboBox *m_videoOutput = nullptr;
    QComboBox *m_scale = nullptr;
    QComboBox *m_unwind = nullptr;
    QComboBox *m_gameLog = nullptr;
    QComboBox *m_drmInit = nullptr;
    QCheckBox *m_jit = nullptr;
    QCheckBox *m_fullscreen = nullptr;
    QCheckBox *m_resizable = nullptr;
    QCheckBox *m_showGameConsole = nullptr;
    QSpinBox *m_pointerScale = nullptr;
    QLineEdit *m_extraArgs = nullptr;

    LaunchOptions m_base;
};

#endif
