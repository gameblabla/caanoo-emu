#include "ControlConfigDialog.h"

#include <QDialogButtonBox>
#include <QEvent>
#include <QFocusEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStringList>
#include <QVBoxLayout>

namespace {

// Translate a Qt key event into the key token understood by the runtime's
// --keyboard-map parser (parseKeyToken): named arrows/edit keys, single letters,
// or digits.  Returns an empty string for keys with no usable token.
QString tokenForKeyEvent(const QKeyEvent *e) {
    switch (e->key()) {
        case Qt::Key_Left:      return QStringLiteral("Left");
        case Qt::Key_Right:     return QStringLiteral("Right");
        case Qt::Key_Up:        return QStringLiteral("Up");
        case Qt::Key_Down:      return QStringLiteral("Down");
        case Qt::Key_Return:    return QStringLiteral("Return");
        case Qt::Key_Enter:     return QStringLiteral("KP_Enter");
        case Qt::Key_Space:     return QStringLiteral("Space");
        case Qt::Key_Tab:       return QStringLiteral("Tab");
        case Qt::Key_Backtab:   return QStringLiteral("Tab");
        case Qt::Key_Backspace: return QStringLiteral("Backspace");
        default: break;
    }
    const int k = e->key();
    if (k >= Qt::Key_A && k <= Qt::Key_Z) return QString(QChar('A' + (k - Qt::Key_A)));
    if (k >= Qt::Key_0 && k <= Qt::Key_9) return QString(QChar('0' + (k - Qt::Key_0)));
    const QString text = e->text();
    if (text.size() == 1 && text.at(0).isPrint() && !text.at(0).isSpace()) return text.toUpper();
    return QString();
}

// A read-only line edit that captures the next key press when focused/clicked,
// so the user remaps a control by pressing the key instead of typing its name.
class KeyCaptureEdit : public QLineEdit {
public:
    explicit KeyCaptureEdit(QWidget *parent = nullptr) : QLineEdit(parent) {
        setReadOnly(true);
        setFocusPolicy(Qt::StrongFocus);
        setPlaceholderText(QStringLiteral("Click, then press a key"));
        setToolTip(QStringLiteral("Click this field and press a key to assign it. Escape cancels."));
    }

protected:
    bool event(QEvent *ev) override {
        // While capturing, route every key press (including Tab) here instead of
        // letting it change focus.
        if (m_capturing && ev->type() == QEvent::KeyPress) {
            keyPressEvent(static_cast<QKeyEvent *>(ev));
            return true;
        }
        return QLineEdit::event(ev);
    }

    void focusInEvent(QFocusEvent *e) override {
        QLineEdit::focusInEvent(e);
        beginCapture();
    }

    void mousePressEvent(QMouseEvent *e) override {
        QLineEdit::mousePressEvent(e);
        beginCapture();
    }

    void focusOutEvent(QFocusEvent *e) override {
        cancelCapture();
        QLineEdit::focusOutEvent(e);
    }

    void keyPressEvent(QKeyEvent *e) override {
        if (!m_capturing) { QLineEdit::keyPressEvent(e); return; }
        switch (e->key()) {
            case Qt::Key_Control:
            case Qt::Key_Shift:
            case Qt::Key_Alt:
            case Qt::Key_Meta:
            case Qt::Key_AltGr:
            case 0:
                return; // wait for a real key
            case Qt::Key_Escape:
                cancelCapture();
                clearFocus();
                return;
            default:
                break;
        }
        const QString token = tokenForKeyEvent(e);
        if (token.isEmpty()) return;
        m_capturing = false;
        setText(token);
        clearFocus();
    }

private:
    void beginCapture() {
        if (m_capturing) return;
        m_saved = text();
        m_capturing = true;
        setText(QStringLiteral("Press a key…"));
    }

    void cancelCapture() {
        if (!m_capturing) return;
        m_capturing = false;
        setText(m_saved);
    }

    bool m_capturing = false;
    QString m_saved;
};

} // namespace

QVector<ControlConfigDialog::Row> ControlConfigDialog::makeRows() {
    QVector<Row> rows;
    auto add = [&rows](const QString &label, const QString &target, const QString &key, int gamepad) {
        Row row;
        row.label = label;
        row.target = target;
        row.defaultKey = key;
        row.defaultGamepad = gamepad;
        rows.push_back(row);
    };

    add(QStringLiteral("D-pad Left / Axis 0 -"),  QStringLiteral("left"),     QStringLiteral("Left"), -1);
    add(QStringLiteral("D-pad Right / Axis 0 +"), QStringLiteral("right"),    QStringLiteral("Right"), -1);
    add(QStringLiteral("D-pad Up / Axis 1 -"),    QStringLiteral("up"),       QStringLiteral("Up"), -1);
    add(QStringLiteral("D-pad Down / Axis 1 +"),  QStringLiteral("down"),     QStringLiteral("Down"), -1);
    add(QStringLiteral("Button 0 / A / South"),   QStringLiteral("0"),        QStringLiteral("C"), 0);
    add(QStringLiteral("Button 1 / B / East"),    QStringLiteral("1"),        QStringLiteral("V"), 1);
    add(QStringLiteral("Button 2 / X / West"),    QStringLiteral("2"),        QStringLiteral("U"), 2);
    add(QStringLiteral("Button 3 / Y / North"),   QStringLiteral("3"),        QStringLiteral("I"), 3);
    add(QStringLiteral("Button 4 / L"),           QStringLiteral("4"),        QStringLiteral("Q"), 4);
    add(QStringLiteral("Button 5 / R"),           QStringLiteral("5"),        QStringLiteral("E"), 5);
    add(QStringLiteral("Button 6 / Volume Down"), QStringLiteral("6"),        QStringLiteral("1"), 6);
    add(QStringLiteral("Button 7 / Volume Up"),   QStringLiteral("7"),        QStringLiteral("2"), 7);
    add(QStringLiteral("Button 8 / Home / Select / OK"), QStringLiteral("8"), QStringLiteral("Z"), 8);
    add(QStringLiteral("Button 9 / Hold / Menu / Back"), QStringLiteral("9"), QStringLiteral("X"), 9);
    add(QStringLiteral("Button 10 / Start"),      QStringLiteral("10"),       QStringLiteral("Return"), 10);
    return rows;
}

QString ControlConfigDialog::normalizeMap(const QString &map) {
    QString out = map.trimmed();
    if (out.startsWith(QStringLiteral("exact:"), Qt::CaseInsensitive)) out = out.mid(6);
    else if (out.startsWith(QLatin1Char('+'))) out = out.mid(1);
    return out.trimmed();
}

QStringList ControlConfigDialog::splitMapItems(const QString &map) {
    QStringList out;
    const QString body = normalizeMap(map);
    for (const QString &raw : body.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const QString item = raw.trimmed();
        if (!item.isEmpty()) out << item;
    }
    return out;
}

ControlConfigDialog::ControlConfigDialog(const QString &keyboardMap, const QString &gamepadMap, QWidget *parent)
    : QDialog(parent), m_rows(makeRows()) {
    setWindowTitle(QStringLiteral("Configure Controls"));
    resize(720, 560);

    QVBoxLayout *outer = new QVBoxLayout(this);
    QLabel *intro = new QLabel(QStringLiteral(
        "Configure the virtual Caanoo controls exposed to the emulated game. "
        "Click a keyboard field and press the key you want to assign (Escape cancels). "
        "Gamepad buttons are Linux /dev/input/js button numbers; gamepad axes 0/1 are used for directions."), this);
    intro->setWordWrap(true);
    outer->addWidget(intro);

    QScrollArea *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    QWidget *panel = new QWidget(scroll);
    QGridLayout *grid = new QGridLayout(panel);
    grid->addWidget(new QLabel(QStringLiteral("Emulated control"), panel), 0, 0);
    grid->addWidget(new QLabel(QStringLiteral("Keyboard key"), panel), 0, 1);
    grid->addWidget(new QLabel(QStringLiteral("Gamepad button"), panel), 0, 2);

    for (int i = 0; i < m_rows.size(); ++i) {
        Row &row = m_rows[i];
        const int y = i + 1;
        grid->addWidget(new QLabel(row.label, panel), y, 0);
        row.keyEdit = new KeyCaptureEdit(panel);
        grid->addWidget(row.keyEdit, y, 1);

        if (row.defaultGamepad >= 0) {
            row.gamepadSpin = new QSpinBox(panel);
            row.gamepadSpin->setRange(-1, 127);
            row.gamepadSpin->setSpecialValueText(QStringLiteral("Unmapped"));
            grid->addWidget(row.gamepadSpin, y, 2);
        } else {
            row.gamepadLabel = new QLabel(QStringLiteral("Axis 0/1"), panel);
            grid->addWidget(row.gamepadLabel, y, 2);
        }
    }
    grid->setColumnStretch(1, 1);
    scroll->setWidget(panel);
    outer->addWidget(scroll, 1);

    QHBoxLayout *presetRow = new QHBoxLayout;
    QPushButton *defaults = new QPushButton(QStringLiteral("Reset to Defaults"), this);
    presetRow->addWidget(defaults);
    presetRow->addStretch(1);
    outer->addLayout(presetRow);
    connect(defaults, &QPushButton::clicked, this, [this] { resetToDefaults(); });

    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    outer->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    resetToDefaults();
    if (!keyboardMap.trimmed().isEmpty()) applyKeyboardMap(keyboardMap);
    if (!gamepadMap.trimmed().isEmpty()) applyGamepadMap(gamepadMap);
}

void ControlConfigDialog::resetToDefaults() {
    for (Row &row : m_rows) {
        if (row.keyEdit) row.keyEdit->setText(row.defaultKey);
        if (row.gamepadSpin) row.gamepadSpin->setValue(row.defaultGamepad);
    }
}

void ControlConfigDialog::applyKeyboardMap(const QString &map) {
    for (const QString &item : splitMapItems(map)) {
        const int eq = item.indexOf(QLatin1Char('='));
        if (eq <= 0) continue;
        const QString key = item.left(eq).trimmed();
        const QString target = item.mid(eq + 1).trimmed();
        for (Row &row : m_rows) {
            if (QString::compare(row.target, target, Qt::CaseInsensitive) == 0 && row.keyEdit) {
                row.keyEdit->setText(key);
                break;
            }
        }
    }
}

void ControlConfigDialog::applyGamepadMap(const QString &map) {
    for (Row &row : m_rows) {
        if (row.gamepadSpin) row.gamepadSpin->setValue(-1);
    }
    for (const QString &item : splitMapItems(map)) {
        const int eq = item.indexOf(QLatin1Char('='));
        if (eq <= 0) continue;
        bool ok = false;
        const int hostButton = item.left(eq).trimmed().toInt(&ok, 10);
        if (!ok) continue;
        const QString target = item.mid(eq + 1).trimmed();
        for (Row &row : m_rows) {
            if (QString::compare(row.target, target, Qt::CaseInsensitive) == 0 && row.gamepadSpin) {
                row.gamepadSpin->setValue(hostButton);
                break;
            }
        }
    }
}

QString ControlConfigDialog::keyboardMap() const {
    QStringList items;
    for (const Row &row : m_rows) {
        if (!row.keyEdit) continue;
        const QString key = row.keyEdit->text().trimmed();
        if (key.isEmpty()) continue;
        items << QStringLiteral("%1=%2").arg(key, row.target);
    }
    return QStringLiteral("exact:%1").arg(items.join(QLatin1Char(',')));
}

QString ControlConfigDialog::gamepadMap() const {
    QStringList items;
    for (const Row &row : m_rows) {
        if (!row.gamepadSpin) continue;
        const int hostButton = row.gamepadSpin->value();
        if (hostButton < 0) continue;
        items << QStringLiteral("%1=%2").arg(hostButton).arg(row.target);
    }
    return QStringLiteral("exact:%1").arg(items.join(QLatin1Char(',')));
}

QString ControlConfigDialog::defaultKeyboardMap() {
    QStringList items;
    for (const Row &row : makeRows()) {
        if (!row.defaultKey.trimmed().isEmpty()) items << QStringLiteral("%1=%2").arg(row.defaultKey, row.target);
    }
    return QStringLiteral("exact:%1").arg(items.join(QLatin1Char(',')));
}

QString ControlConfigDialog::defaultGamepadMap() {
    QStringList items;
    for (const Row &row : makeRows()) {
        if (row.defaultGamepad >= 0) items << QStringLiteral("%1=%2").arg(row.defaultGamepad).arg(row.target);
    }
    return QStringLiteral("exact:%1").arg(items.join(QLatin1Char(',')));
}
