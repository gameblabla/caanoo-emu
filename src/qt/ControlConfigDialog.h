#ifndef CAANOO_QT_CONTROLCONFIGDIALOG_H
#define CAANOO_QT_CONTROLCONFIGDIALOG_H

#include <QDialog>
#include <QString>
#include <QVector>

class QLineEdit;
class QLabel;
class QSpinBox;

class ControlConfigDialog : public QDialog {
public:
    explicit ControlConfigDialog(const QString &keyboardMap, const QString &gamepadMap, QWidget *parent = nullptr);

    QString keyboardMap() const;
    QString gamepadMap() const;

    static QString defaultKeyboardMap();
    static QString defaultGamepadMap();

private:
    struct Row {
        QString label;
        QString target;
        QString defaultKey;
        int defaultGamepad = -1;
        QLineEdit *keyEdit = nullptr;
        QSpinBox *gamepadSpin = nullptr;
        QLabel *gamepadLabel = nullptr;
    };

    void resetToDefaults();
    void applyKeyboardMap(const QString &map);
    void applyGamepadMap(const QString &map);
    static QVector<Row> makeRows();
    static QString normalizeMap(const QString &map);
    static QStringList splitMapItems(const QString &map);

    QVector<Row> m_rows;
};

#endif
