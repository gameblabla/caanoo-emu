#include "SettingsDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>
#include <QVBoxLayout>

int SettingsDialog::indexForData(QComboBox *box, const QString &data) {
    const int idx = box->findData(data);
    return idx >= 0 ? idx : 0;
}

SettingsDialog::SettingsDialog(const LaunchOptions &options, QWidget *parent)
    : QDialog(parent), m_base(options) {
    setWindowTitle(QStringLiteral("Emulation Settings"));

    QVBoxLayout *outer = new QVBoxLayout(this);
    QGroupBox *box = new QGroupBox(QStringLiteral("Runtime"), this);
    QFormLayout *form = new QFormLayout(box);

    m_backend = new QComboBox(box);
    m_backend->addItem(QStringLiteral("gles1vk/Vulkan via SDL2 native window"), QStringLiteral("sdl2"));
    m_backend->addItem(QStringLiteral("Mesa/system GLES via SDL_GL"), QStringLiteral("mesa"));
    m_backend->addItem(QStringLiteral("Compatibility stub / headless"), QStringLiteral("stub"));
    form->addRow(QStringLiteral("GLES backend:"), m_backend);

    m_videoOutput = new QComboBox(box);
    m_videoOutput->addItem(QStringLiteral("Auto from ELF imports"), QStringLiteral("auto"));
    m_videoOutput->addItem(QStringLiteral("Force GLES/EGL presenter"), QStringLiteral("gles"));
    m_videoOutput->addItem(QStringLiteral("Force SDL software framebuffer"), QStringLiteral("software"));
    form->addRow(QStringLiteral("Video output:"), m_videoOutput);

    m_scale = new QComboBox(box);
    m_scale->addItem(QStringLiteral("Keep aspect"), QStringLiteral("keep-aspect"));
    m_scale->addItem(QStringLiteral("Integer scaling"), QStringLiteral("integer"));
    m_scale->addItem(QStringLiteral("Stretch"), QStringLiteral("stretch"));
    form->addRow(QStringLiteral("Scale:"), m_scale);

    m_unwind = new QComboBox(box);
    m_unwind->addItem(QStringLiteral("SJLJ emulate"), QStringLiteral("sjlj"));
    m_unwind->addItem(QStringLiteral("No-op"), QStringLiteral("noop"));
    m_unwind->addItem(QStringLiteral("Abort on unwind"), QStringLiteral("abort"));
    form->addRow(QStringLiteral("Unwind:"), m_unwind);

    m_gameLog = new QComboBox(box);
    m_gameLog->addItem(QStringLiteral("Auto: write log beside game"), QStringLiteral("auto"));
    m_gameLog->addItem(QStringLiteral("Discard game stdout/stderr"), QStringLiteral("off"));
    m_gameLog->addItem(QStringLiteral("Print game stdout/stderr to terminal"), QStringLiteral("console"));
    form->addRow(QStringLiteral("Game log:"), m_gameLog);

    m_drmInit = new QComboBox(box);
    m_drmInit->addItem(QStringLiteral("Auto (NED zero-result)"), QStringLiteral("auto"));
    m_drmInit->addItem(QStringLiteral("NED init returns zero"), QStringLiteral("zero"));
    m_drmInit->addItem(QStringLiteral("NED init returns one"), QStringLiteral("one"));
    form->addRow(QStringLiteral("Encrypted-file init:"), m_drmInit);

    m_pointerScale = new QSpinBox(box);
    m_pointerScale->setRange(1, 4);
    m_pointerScale->setToolTip(QStringLiteral("Touch-release coordinate multiplier. Some titles (e.g. Propis) need 2 for drag/swipe gestures."));
    form->addRow(QStringLiteral("Touch release scale:"), m_pointerScale);

    m_extraArgs = new QLineEdit(box);
    form->addRow(QStringLiteral("Extra arguments:"), m_extraArgs);

    QWidget *checks = new QWidget(box);
    QHBoxLayout *checkLayout = new QHBoxLayout(checks);
    checkLayout->setContentsMargins(0, 0, 0, 0);
    m_jit = new QCheckBox(QStringLiteral("JIT"), checks);
    m_fullscreen = new QCheckBox(QStringLiteral("Fullscreen"), checks);
    m_resizable = new QCheckBox(QStringLiteral("Resizable host"), checks);
    m_showGameConsole = new QCheckBox(QStringLiteral("Console game log"), checks);
    checkLayout->addWidget(m_jit);
    checkLayout->addWidget(m_fullscreen);
    checkLayout->addWidget(m_resizable);
    checkLayout->addWidget(m_showGameConsole);
    checkLayout->addStretch(1);
    form->addRow(QStringLiteral("Options:"), checks);

    outer->addWidget(box);

    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    outer->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    // Seed widgets from the incoming options.
    m_backend->setCurrentIndex(indexForData(m_backend, options.backend));
    m_videoOutput->setCurrentIndex(indexForData(m_videoOutput, options.videoOutput));
    m_scale->setCurrentIndex(indexForData(m_scale, options.scaleMode));
    m_unwind->setCurrentIndex(indexForData(m_unwind, options.unwindMode));
    m_gameLog->setCurrentIndex(indexForData(m_gameLog, options.gameLogMode));
    m_drmInit->setCurrentIndex(indexForData(m_drmInit, options.drmInitSuccess));
    m_pointerScale->setValue(options.pointerScale > 0 ? options.pointerScale : 1);
    m_extraArgs->setText(options.extraArgs);
    m_jit->setChecked(options.jit);
    m_fullscreen->setChecked(options.fullscreen);
    m_resizable->setChecked(options.resizable);
    m_showGameConsole->setChecked(options.showGameConsole);
}

LaunchOptions SettingsDialog::options() const {
    LaunchOptions o = m_base;
    o.backend = m_backend->currentData().toString();
    o.videoOutput = m_videoOutput->currentData().toString();
    o.scaleMode = m_scale->currentData().toString();
    o.unwindMode = m_unwind->currentData().toString();
    o.gameLogMode = m_gameLog->currentData().toString();
    o.drmInitSuccess = m_drmInit->currentData().toString();
    o.pointerScale = m_pointerScale->value();
    o.extraArgs = m_extraArgs->text();
    o.jit = m_jit->isChecked();
    o.fullscreen = m_fullscreen->isChecked();
    o.resizable = m_resizable->isChecked();
    o.showGameConsole = m_showGameConsole->isChecked();
    return o;
}
