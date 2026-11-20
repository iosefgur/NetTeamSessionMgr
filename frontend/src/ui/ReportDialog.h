#pragma once
// Shape Reports dialog: a preset or a custom definition (scope, shapes or
// connectors, columns, group-by with counts, sort), a live preview, and
// Copy (tab-separated: pastes into Excel as cells) / Export CSV / Export HTML.
// LegendWidget: the Data Graphics legend in a corner of the drawing window.

#include "model/Report.h"

#include <QDialog>
#include <QFrame>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QTableWidget;

namespace visio {

class PageSet;
class VisioScene;

class ReportDialog : public QDialog {
    Q_OBJECT
public:
    ReportDialog(const VisioScene* scene, const PageSet* pages, const QStringList& selection,
                 QWidget* parent = nullptr);
    ReportDefinition definition() const;
    const ReportTable& table() const { return m_table; }
    void choosePreset(int index); // for tests
    bool exportTo(const QString& path); // .csv / .html (.htm) by suffix

private:
    void loadDefinition(const ReportDefinition& def);
    void fillColumns(const QStringList& checked);
    void refresh();

    const VisioScene* m_scene = nullptr;
    const PageSet* m_pages = nullptr;
    QStringList m_selection;
    QVector<ReportDefinition> m_presets;
    ReportTable m_table;
    bool m_loading = false;
    QStringList m_shapeKinds; // of the loaded preset
    QComboBox* m_preset = nullptr;
    QButtonGroup* m_scope = nullptr;
    QButtonGroup* m_kind = nullptr;
    QListWidget* m_columns = nullptr;
    QComboBox* m_groupBy = nullptr;
    QComboBox* m_sortBy = nullptr;
    QCheckBox* m_countsOnly = nullptr;
    QTableWidget* m_preview = nullptr;
    QLabel* m_summary = nullptr;
};

class LegendWidget : public QFrame {
    Q_OBJECT
public:
    struct Section {
        QString title;
        QVector<QPair<QString, QString>> entries; // value -> "#RRGGBB" / "icon:<name>"
    };
    explicit LegendWidget(QWidget* parent);
    void setSections(const QVector<Section>& sections); // empty = hidden
    const QVector<Section>& sections() const { return m_sections; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QVector<Section> m_sections;
};

} // namespace visio
