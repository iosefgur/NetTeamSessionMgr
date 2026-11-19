#pragma once
// "Connect to..." - pick the other end of a new connector by name instead of
// dragging (shapes far apart or too small at the current zoom). Lists every
// shape (except the source) with its kind and key Shape Data; typing filters
// by name and property values like the Find pane. Enter / double-click picks.

#include <QDialog>
#include <QString>

class QLabel;
class QLineEdit;
class QListWidget;

namespace visio {

class VisioScene;

class ConnectDialog : public QDialog {
    Q_OBJECT
public:
    ConnectDialog(VisioScene* scene, const QString& sourceId, QWidget* parent = nullptr);

    QString targetId() const { return m_target; }

    void accept() override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override; // arrows in the search box move the list

private:
    void refill();

    VisioScene* m_scene = nullptr; // not owned
    QString m_source;
    QString m_target;
    QLineEdit* m_filter = nullptr;
    QListWidget* m_list = nullptr;
    QLabel* m_count = nullptr;
};

} // namespace visio
