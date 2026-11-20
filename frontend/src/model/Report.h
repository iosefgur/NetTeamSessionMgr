#pragma once
// Shape Reports (Visio "Shape Reports"): a table of shapes or connectors with
// chosen columns, optionally grouped (with counts) and sorted, exported as CSV,
// HTML or tab-separated text (clipboard -> Excel).
//
// Columns are Shape / Connector Data keys, or these built-ins:
//   @label  Name        @shape  Shape       @page  Page     @container Container
//   @from   From        @to     To          (connectors: the shapes at the ends)

#include <QString>
#include <QStringList>
#include <QVector>

namespace visio {

class PageSet;
class VisioScene;

struct ReportDefinition {
    enum class Scope { Page, AllPages, Selection };
    enum class Kind { Shapes, Connectors };
    QString name;
    Scope scope = Scope::Page;
    Kind kind = Kind::Shapes;
    QStringList shapeKinds; // shapes only; empty = every shape except containers
    QStringList columns;
    QString groupBy;        // a column; "" = none
    bool countsOnly = false; // with groupBy: one row per group with its count
    QString sortBy;         // a column; "" = name
};

struct ReportTable {
    QString title;
    QStringList headers;
    QVector<QStringList> rows;
    QVector<QPair<QString, int>> groups; // group value -> count (when grouped)
    int objects = 0;                      // objects in the report
};

QString columnTitle(const QString& column);
QVector<ReportDefinition> reportPresets();
// Built-ins + every data key used by objects of that kind (A-Z).
QStringList availableColumns(const VisioScene* scene, ReportDefinition::Kind kind);
ReportTable runReport(const VisioScene* scene, const PageSet* pages, const ReportDefinition& def,
                      const QStringList& selection = {});

QString reportToCsv(const ReportTable& table);
QString reportToTsv(const ReportTable& table);  // for the clipboard (Excel pastes it as cells)
QString reportToHtml(const ReportTable& table); // a standalone page

} // namespace visio
