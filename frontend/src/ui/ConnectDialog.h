#pragma once
// "Connect to..." - pick the other end of a new connector by name instead of
// dragging (shapes far apart or too small at the current zoom). Lists every
// shape (except the source) with its kind and key Shape Data; typing filters
// by name and property values like the Find pane. Enter / double-click picks.
// Purpose::LinkTarget: the target of a shape's link - shapes and containers on EVERY
// page (with the page name), except the shape itself (`sourceId`). A Page box narrows
// the list to one page ("All pages" by default; the present target's page when
// changing a link).

#include <QDialog>
#include <QString>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;

namespace visio {

class VisioScene;

class ConnectDialog : public QDialog {
    Q_OBJECT
public:
    enum class Purpose { Connect, LinkTarget };
    ConnectDialog(VisioScene* scene, const QString& sourceId, QWidget* parent = nullptr,
                  Purpose purpose = Purpose::Connect, const QString& current = QString());

    QString targetId() const { return m_target; }
    // LinkTarget: the page the list is limited to ("" = all pages).
    QString pageFilter() const;
    void setPageFilter(const QString& pageId);

    void accept() override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override; // arrows in the search box move the list

private:
    void refill();

    VisioScene* m_scene = nullptr; // not owned
    QString m_source;
    Purpose m_purpose = Purpose::Connect;
    QString m_current; // preselected (a Link's present target)
    QString m_target;
    QLineEdit* m_filter = nullptr;
    QComboBox* m_page = nullptr; // LinkTarget only
    QListWidget* m_list = nullptr;
    QLabel* m_count = nullptr;
};

} // namespace visio
