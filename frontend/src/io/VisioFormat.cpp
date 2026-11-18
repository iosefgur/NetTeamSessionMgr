#include "io/VisioFormat.h"

#include "io/ZipArchive.h"

#include <QColor>
#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>
#include <QLineF>
#include <QTransform>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include <cmath>
#include <functional>
#include <QtMath>
#include <tuple>

namespace visio::io {

namespace {
constexpr double kPi = 3.14159265358979323846;
} // namespace

namespace {

constexpr qreal kPx = 96.0; // scene pixels per inch (Visio's internal unit)

const QString kNs = QStringLiteral("http://schemas.microsoft.com/office/visio/2012/main");
const QString kNsR = QStringLiteral("http://schemas.openxmlformats.org/officeDocument/2006/relationships");
const QString kRelNs = QStringLiteral("http://schemas.openxmlformats.org/package/2006/relationships");
const QString kRelDocument = QStringLiteral("http://schemas.microsoft.com/visio/2010/relationships/document");
const QString kRelPages = QStringLiteral("http://schemas.microsoft.com/visio/2010/relationships/pages");
const QString kRelPage = QStringLiteral("http://schemas.microsoft.com/visio/2010/relationships/page");
const QString kRelMasters = QStringLiteral("http://schemas.microsoft.com/visio/2010/relationships/masters");
const QString kRelMaster = QStringLiteral("http://schemas.microsoft.com/visio/2010/relationships/master");
const QString kRelCore =
    QStringLiteral("http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties");
const QString kRelApp =
    QStringLiteral("http://schemas.openxmlformats.org/officeDocument/2006/relationships/extended-properties");

QString mainContentType(VisioKind k)
{
    switch (k) {
    case VisioKind::DrawingMacro: return QStringLiteral("application/vnd.ms-visio.drawing.macroEnabled.main+xml");
    case VisioKind::Template: return QStringLiteral("application/vnd.ms-visio.template.main+xml");
    case VisioKind::TemplateMacro: return QStringLiteral("application/vnd.ms-visio.template.macroEnabled.main+xml");
    case VisioKind::Stencil: return QStringLiteral("application/vnd.ms-visio.stencil.main+xml");
    case VisioKind::StencilMacro: return QStringLiteral("application/vnd.ms-visio.stencil.macroEnabled.main+xml");
    default: return QStringLiteral("application/vnd.ms-visio.drawing.main+xml");
    }
}

QString num(qreal v) { return QString::number(v, 'g', 12); }

// Default look of a shape kind (mirrors VisioNodeItem's palette).
QColor accentFor(const QString& shape)
{
    static const QHash<QString, QColor> c{
        {QStringLiteral("router"), QColor(0x0E, 0xA5, 0xE9)},  {QStringLiteral("switch"), QColor(0x10, 0xB9, 0x81)},
        {QStringLiteral("firewall"), QColor(0xF9, 0x73, 0x16)}, {QStringLiteral("server"), QColor(0x63, 0x66, 0xF1)},
        {QStringLiteral("workstation"), QColor(0x8B, 0x5C, 0xF6)},
        {QStringLiteral("access_point"), QColor(0xEC, 0x48, 0x99)},
        {QStringLiteral("database"), QColor(0xD9, 0x77, 0x06)}, {QStringLiteral("cloud"), QColor(0x38, 0xBD, 0xF8)}};
    return c.value(shape, QColor(0x64, 0x74, 0x8B));
}

bool isBasic(const QString& s)
{
    static const QStringList b{QStringLiteral("rectangle"), QStringLiteral("rounded"), QStringLiteral("ellipse"),
                               QStringLiteral("diamond"),   QStringLiteral("text"),    QStringLiteral("cloud"),
                               QStringLiteral("database")};
    return b.contains(s);
}

QString rowName(const QString& key, QSet<QString>* used)
{
    QString n = key;
    n.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_]")), QStringLiteral("_"));
    if (n.isEmpty() || n.at(0).isDigit())
        n.prepend(QLatin1Char('P'));
    QString unique = n;
    for (int i = 2; used->contains(unique.toLower()); ++i)
        unique = n + QString::number(i);
    used->insert(unique.toLower());
    return unique;
}

// ---------------------------------------------------------------------------
// Package parts
// ---------------------------------------------------------------------------

class Xml {
public:
    Xml()
        : w(&buf)
    {
        w.writeStartDocument(QStringLiteral("1.0"), true);
    }
    QByteArray done()
    {
        w.writeEndDocument();
        return buf;
    }
    QByteArray buf;
    QXmlStreamWriter w;
};

QByteArray relsXml(const QList<std::tuple<QString, QString, QString>>& rels)
{
    Xml x;
    x.w.writeDefaultNamespace(kRelNs);
    x.w.writeStartElement(kRelNs, QStringLiteral("Relationships"));
    for (const auto& [id, type, target] : rels) {
        x.w.writeStartElement(kRelNs, QStringLiteral("Relationship"));
        x.w.writeAttribute(QStringLiteral("Id"), id);
        x.w.writeAttribute(QStringLiteral("Type"), type);
        x.w.writeAttribute(QStringLiteral("Target"), target);
        x.w.writeEndElement();
    }
    x.w.writeEndElement();
    return x.done();
}

QByteArray contentTypesXml(VisioKind kind, bool pages, int masters)
{
    const QString ns = QStringLiteral("http://schemas.openxmlformats.org/package/2006/content-types");
    Xml x;
    x.w.writeDefaultNamespace(ns);
    x.w.writeStartElement(ns, QStringLiteral("Types"));
    auto def = [&](const QString& ext, const QString& ct) {
        x.w.writeStartElement(ns, QStringLiteral("Default"));
        x.w.writeAttribute(QStringLiteral("Extension"), ext);
        x.w.writeAttribute(QStringLiteral("ContentType"), ct);
        x.w.writeEndElement();
    };
    auto over = [&](const QString& part, const QString& ct) {
        x.w.writeStartElement(ns, QStringLiteral("Override"));
        x.w.writeAttribute(QStringLiteral("PartName"), part);
        x.w.writeAttribute(QStringLiteral("ContentType"), ct);
        x.w.writeEndElement();
    };
    def(QStringLiteral("rels"), QStringLiteral("application/vnd.openxmlformats-package.relationships+xml"));
    def(QStringLiteral("xml"), QStringLiteral("application/xml"));
    over(QStringLiteral("/visio/document.xml"), mainContentType(kind));
    if (pages) {
        over(QStringLiteral("/visio/pages/pages.xml"), QStringLiteral("application/vnd.ms-visio.pages+xml"));
        over(QStringLiteral("/visio/pages/page1.xml"), QStringLiteral("application/vnd.ms-visio.page+xml"));
    }
    if (masters > 0) {
        over(QStringLiteral("/visio/masters/masters.xml"), QStringLiteral("application/vnd.ms-visio.masters+xml"));
        for (int i = 1; i <= masters; ++i)
            over(QStringLiteral("/visio/masters/master%1.xml").arg(i), QStringLiteral("application/vnd.ms-visio.master+xml"));
    }
    over(QStringLiteral("/docProps/core.xml"), QStringLiteral("application/vnd.openxmlformats-package.core-properties+xml"));
    over(QStringLiteral("/docProps/app.xml"),
         QStringLiteral("application/vnd.openxmlformats-officedocument.extended-properties+xml"));
    x.w.writeEndElement();
    return x.done();
}

QByteArray coreXml(const QString& title)
{
    const QString cp = QStringLiteral("http://schemas.openxmlformats.org/package/2006/metadata/core-properties");
    const QString dc = QStringLiteral("http://purl.org/dc/elements/1.1/");
    const QString dcterms = QStringLiteral("http://purl.org/dc/terms/");
    const QString xsi = QStringLiteral("http://www.w3.org/2001/XMLSchema-instance");
    Xml x;
    x.w.writeNamespace(cp, QStringLiteral("cp"));
    x.w.writeNamespace(dc, QStringLiteral("dc"));
    x.w.writeNamespace(dcterms, QStringLiteral("dcterms"));
    x.w.writeNamespace(xsi, QStringLiteral("xsi"));
    x.w.writeStartElement(cp, QStringLiteral("coreProperties"));
    x.w.writeTextElement(dc, QStringLiteral("title"), title);
    x.w.writeTextElement(dc, QStringLiteral("creator"), QStringLiteral("NetTeamSessionMgr"));
    x.w.writeStartElement(dcterms, QStringLiteral("created"));
    x.w.writeAttribute(xsi, QStringLiteral("type"), QStringLiteral("dcterms:W3CDTF"));
    x.w.writeCharacters(QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    x.w.writeEndElement();
    x.w.writeEndElement();
    return x.done();
}

QByteArray appXml()
{
    const QString ns = QStringLiteral("http://schemas.openxmlformats.org/officeDocument/2006/extended-properties");
    Xml x;
    x.w.writeDefaultNamespace(ns);
    x.w.writeStartElement(ns, QStringLiteral("Properties"));
    x.w.writeTextElement(ns, QStringLiteral("Application"), QStringLiteral("NetTeamSessionMgr Network Designer"));
    x.w.writeTextElement(ns, QStringLiteral("DocSecurity"), QStringLiteral("0"));
    x.w.writeEndElement();
    return x.done();
}

void cell(QXmlStreamWriter& w, const QString& n, const QString& v, const QString& u = QString(),
          const QString& f = QString())
{
    w.writeStartElement(kNs, QStringLiteral("Cell"));
    w.writeAttribute(QStringLiteral("N"), n);
    w.writeAttribute(QStringLiteral("V"), v);
    if (!u.isEmpty())
        w.writeAttribute(QStringLiteral("U"), u);
    if (!f.isEmpty())
        w.writeAttribute(QStringLiteral("F"), f);
    w.writeEndElement();
}

QByteArray documentXml()
{
    Xml x;
    QXmlStreamWriter& w = x.w;
    w.writeDefaultNamespace(kNs);
    w.writeNamespace(kNsR, QStringLiteral("r"));
    w.writeStartElement(kNs, QStringLiteral("VisioDocument"));
    w.writeAttribute(QStringLiteral("xml:space"), QStringLiteral("preserve"));
    w.writeStartElement(kNs, QStringLiteral("DocumentSettings"));
    w.writeAttribute(QStringLiteral("TopPage"), QStringLiteral("0"));
    w.writeAttribute(QStringLiteral("DefaultTextStyle"), QStringLiteral("0"));
    w.writeAttribute(QStringLiteral("DefaultLineStyle"), QStringLiteral("0"));
    w.writeAttribute(QStringLiteral("DefaultFillStyle"), QStringLiteral("0"));
    w.writeAttribute(QStringLiteral("DefaultGuideStyle"), QStringLiteral("0"));
    w.writeTextElement(kNs, QStringLiteral("GlueSettings"), QStringLiteral("9"));
    w.writeTextElement(kNs, QStringLiteral("SnapSettings"), QStringLiteral("65847"));
    w.writeTextElement(kNs, QStringLiteral("SnapExtensions"), QStringLiteral("34"));
    w.writeTextElement(kNs, QStringLiteral("DynamicGridEnabled"), QStringLiteral("1"));
    w.writeTextElement(kNs, QStringLiteral("ProtectStyles"), QStringLiteral("0"));
    w.writeTextElement(kNs, QStringLiteral("ProtectShapes"), QStringLiteral("0"));
    w.writeTextElement(kNs, QStringLiteral("ProtectMasters"), QStringLiteral("0"));
    w.writeTextElement(kNs, QStringLiteral("ProtectBkgnds"), QStringLiteral("0"));
    w.writeEndElement();
    w.writeStartElement(kNs, QStringLiteral("Colors"));
    const char* colors[] = {"#000000", "#FFFFFF"};
    for (int i = 0; i < 2; ++i) {
        w.writeStartElement(kNs, QStringLiteral("ColorEntry"));
        w.writeAttribute(QStringLiteral("IX"), QString::number(i));
        w.writeAttribute(QStringLiteral("RGB"), QLatin1String(colors[i]));
        w.writeEndElement();
    }
    w.writeEndElement();
    w.writeStartElement(kNs, QStringLiteral("FaceNames"));
    w.writeStartElement(kNs, QStringLiteral("FaceName"));
    w.writeAttribute(QStringLiteral("NameU"), QStringLiteral("Calibri"));
    w.writeAttribute(QStringLiteral("CharSets"), QStringLiteral("1073742335 -65536"));
    w.writeAttribute(QStringLiteral("Panose"), QStringLiteral("2 15 5 2 2 2 4 3 2 4"));
    w.writeAttribute(QStringLiteral("Flags"), QStringLiteral("325"));
    w.writeEndElement();
    w.writeEndElement();
    w.writeStartElement(kNs, QStringLiteral("StyleSheets"));
    w.writeStartElement(kNs, QStringLiteral("StyleSheet"));
    w.writeAttribute(QStringLiteral("ID"), QStringLiteral("0"));
    w.writeAttribute(QStringLiteral("NameU"), QStringLiteral("No Style"));
    w.writeAttribute(QStringLiteral("Name"), QStringLiteral("No Style"));
    const QList<std::pair<const char*, const char*>> base{
        {"EnableLineProps", "1"}, {"EnableFillProps", "1"}, {"EnableTextProps", "1"}, {"HideForApply", "0"},
        {"LineWeight", "0.01041666666666667"}, {"LineColor", "0"}, {"LinePattern", "1"}, {"Rounding", "0"},
        {"EndArrowSize", "2"}, {"BeginArrow", "0"}, {"EndArrow", "0"}, {"LineCap", "0"}, {"BeginArrowSize", "2"},
        {"LineColorTrans", "0"}, {"CompoundType", "0"}, {"FillForegnd", "1"}, {"FillBkgnd", "0"},
        {"FillPattern", "1"}, {"ShdwForegnd", "0"}, {"ShdwPattern", "0"}, {"FillForegndTrans", "0"},
        {"FillBkgndTrans", "0"}, {"ShdwForegndTrans", "0"}, {"ShapeShdwType", "0"}, {"ShapeShdwOffsetX", "0"},
        {"ShapeShdwOffsetY", "0"}, {"ShapeShdwObliqueAngle", "0"}, {"ShapeShdwScaleFactor", "1"},
        {"ShapeShdwBlur", "0"}, {"ShapeShdwShow", "0"}, {"LeftMargin", "0.05555555555555555"},
        {"RightMargin", "0.05555555555555555"}, {"TopMargin", "0.05555555555555555"},
        {"BottomMargin", "0.05555555555555555"}, {"VerticalAlign", "1"}, {"TextBkgnd", "0"},
        {"DefaultTabStop", "0.5"}, {"TextDirection", "0"}, {"TextBkgndTrans", "0"}};
    for (const auto& [n, v] : base)
        cell(w, QLatin1String(n), QLatin1String(v));
    w.writeStartElement(kNs, QStringLiteral("Section"));
    w.writeAttribute(QStringLiteral("N"), QStringLiteral("Character"));
    w.writeStartElement(kNs, QStringLiteral("Row"));
    w.writeAttribute(QStringLiteral("IX"), QStringLiteral("0"));
    cell(w, QStringLiteral("Font"), QStringLiteral("Calibri"));
    cell(w, QStringLiteral("Color"), QStringLiteral("0"));
    cell(w, QStringLiteral("Style"), QStringLiteral("0"));
    cell(w, QStringLiteral("Case"), QStringLiteral("0"));
    cell(w, QStringLiteral("Pos"), QStringLiteral("0"));
    cell(w, QStringLiteral("FontScale"), QStringLiteral("1"));
    cell(w, QStringLiteral("Size"), QStringLiteral("0.1666666666666667"));
    w.writeEndElement();
    w.writeEndElement();
    w.writeStartElement(kNs, QStringLiteral("Section"));
    w.writeAttribute(QStringLiteral("N"), QStringLiteral("Paragraph"));
    w.writeStartElement(kNs, QStringLiteral("Row"));
    w.writeAttribute(QStringLiteral("IX"), QStringLiteral("0"));
    cell(w, QStringLiteral("HorzAlign"), QStringLiteral("1"));
    w.writeEndElement();
    w.writeEndElement();
    w.writeEndElement(); // StyleSheet
    w.writeEndElement(); // StyleSheets
    w.writeStartElement(kNs, QStringLiteral("DocumentSheet"));
    w.writeAttribute(QStringLiteral("NameU"), QStringLiteral("TheDoc"));
    w.writeAttribute(QStringLiteral("Name"), QStringLiteral("TheDoc"));
    w.writeAttribute(QStringLiteral("LineStyle"), QStringLiteral("0"));
    w.writeAttribute(QStringLiteral("FillStyle"), QStringLiteral("0"));
    w.writeAttribute(QStringLiteral("TextStyle"), QStringLiteral("0"));
    cell(w, QStringLiteral("OutputFormat"), QStringLiteral("0"));
    cell(w, QStringLiteral("LockPreview"), QStringLiteral("0"));
    cell(w, QStringLiteral("AddMarkup"), QStringLiteral("0"));
    cell(w, QStringLiteral("ViewMarkup"), QStringLiteral("0"));
    cell(w, QStringLiteral("DocLockReplace"), QStringLiteral("0"), QStringLiteral("BOOL"));
    cell(w, QStringLiteral("NoCoauth"), QStringLiteral("0"), QStringLiteral("BOOL"));
    w.writeEndElement();
    w.writeEndElement(); // VisioDocument
    return x.done();
}

// ---------------------------------------------------------------------------
// Shapes
// ---------------------------------------------------------------------------

struct PageFrame {
    QPointF origin; // scene px at the page's top-left
    qreal heightIn = 11;
    qreal x(qreal px) const { return (px - origin.x()) / kPx; }
    qreal y(qreal py) const { return heightIn - (py - origin.y()) / kPx; }
};

void userRow(QXmlStreamWriter& w, const QString& n, const QString& v)
{
    w.writeStartElement(kNs, QStringLiteral("Row"));
    w.writeAttribute(QStringLiteral("N"), n);
    cell(w, QStringLiteral("Value"), v, QStringLiteral("STR"));
    cell(w, QStringLiteral("Prompt"), QString());
    w.writeEndElement();
}

void geomRow(QXmlStreamWriter& w, int ix, const QString& t, const QList<std::pair<QString, qreal>>& cells)
{
    w.writeStartElement(kNs, QStringLiteral("Row"));
    w.writeAttribute(QStringLiteral("T"), t);
    w.writeAttribute(QStringLiteral("IX"), QString::number(ix));
    for (const auto& [n, v] : cells)
        cell(w, n, num(v));
    w.writeEndElement();
}

QString linePatternFor(const QString& p)
{
    if (p == QLatin1String("dash"))
        return QStringLiteral("2");
    if (p == QLatin1String("dot"))
        return QStringLiteral("3");
    if (p == QLatin1String("dashdot"))
        return QStringLiteral("4");
    return QStringLiteral("1");
}

QString arrowFor(const QString& kind)
{
    if (kind == QLatin1String("arrow"))
        return QStringLiteral("4");
    if (kind == QLatin1String("open"))
        return QStringLiteral("1");
    if (kind == QLatin1String("diamond"))
        return QStringLiteral("22");
    if (kind == QLatin1String("circle"))
        return QStringLiteral("10");
    return QStringLiteral("0");
}

void writeShapeData(QXmlStreamWriter& w, const QJsonObject& data)
{
    if (data.isEmpty())
        return;
    w.writeStartElement(kNs, QStringLiteral("Section"));
    w.writeAttribute(QStringLiteral("N"), QStringLiteral("Property"));
    QSet<QString> used;
    for (auto it = data.constBegin(); it != data.constEnd(); ++it) {
        w.writeStartElement(kNs, QStringLiteral("Row"));
        w.writeAttribute(QStringLiteral("N"), rowName(it.key(), &used));
        const QJsonValue v = it.value();
        if (v.isDouble()) {
            cell(w, QStringLiteral("Value"), num(v.toDouble()));
            cell(w, QStringLiteral("Type"), QStringLiteral("2"));
        } else if (v.isBool()) {
            cell(w, QStringLiteral("Value"), v.toBool() ? QStringLiteral("TRUE") : QStringLiteral("FALSE"),
                 QStringLiteral("BOOL"));
            cell(w, QStringLiteral("Type"), QStringLiteral("3"));
        } else {
            cell(w, QStringLiteral("Value"), v.toVariant().toString(), QStringLiteral("STR"));
            cell(w, QStringLiteral("Type"), QStringLiteral("0"));
        }
        cell(w, QStringLiteral("Label"), it.key());
        cell(w, QStringLiteral("Prompt"), QString());
        w.writeEndElement();
    }
    w.writeEndElement();
}

// A device / basic shape / container / path; `rect` in scene px (absolute).
void writeNodeShape(QXmlStreamWriter& w, int id, const QString& uuid, const QString& parentUuid, bool container,
                    const QJsonObject& props, const QRectF& rect, const PageFrame& page)
{
    const QString shape = container ? QStringLiteral("container")
                                    : props.value(QStringLiteral("shape")).toString(QStringLiteral("rectangle"));
    const QString label = props.value(QStringLiteral("label")).toString();
    const qreal wIn = std::max<qreal>(rect.width(), 1.0) / kPx, hIn = std::max<qreal>(rect.height(), 1.0) / kPx;

    w.writeStartElement(kNs, QStringLiteral("Shape"));
    w.writeAttribute(QStringLiteral("ID"), QString::number(id));
    w.writeAttribute(QStringLiteral("NameU"), QStringLiteral("%1.%2").arg(shape).arg(id));
    w.writeAttribute(QStringLiteral("Name"), label.isEmpty() ? QStringLiteral("%1.%2").arg(shape).arg(id)
                                                             : label.left(200));
    w.writeAttribute(QStringLiteral("Type"), QStringLiteral("Shape"));
    w.writeAttribute(QStringLiteral("LineStyle"), QStringLiteral("0"));
    w.writeAttribute(QStringLiteral("FillStyle"), QStringLiteral("0"));
    w.writeAttribute(QStringLiteral("TextStyle"), QStringLiteral("0"));
    cell(w, QStringLiteral("PinX"), num(page.x(rect.center().x())));
    cell(w, QStringLiteral("PinY"), num(page.y(rect.center().y())));
    cell(w, QStringLiteral("Width"), num(wIn));
    cell(w, QStringLiteral("Height"), num(hIn));
    cell(w, QStringLiteral("LocPinX"), num(wIn / 2), QString(), QStringLiteral("Width*0.5"));
    cell(w, QStringLiteral("LocPinY"), num(hIn / 2), QString(), QStringLiteral("Height*0.5"));
    cell(w, QStringLiteral("Angle"), QStringLiteral("0"));
    cell(w, QStringLiteral("FlipX"), QStringLiteral("0"));
    cell(w, QStringLiteral("FlipY"), QStringLiteral("0"));

    const QColor accent = accentFor(shape);
    QColor line = QColor::fromString(props.value(QStringLiteral("line_color")).toString());
    if (!line.isValid())
        line = container ? QColor(0x64, 0x74, 0x8B) : accent.darker(120);
    QColor fill = QColor::fromString(props.value(QStringLiteral("fill")).toString());
    if (!fill.isValid())
        fill = container ? QColor(0xF8, 0xFA, 0xFC) : isBasic(shape) ? accent.lighter(175) : QColor(Qt::white);
    const bool noLine = line.alpha() == 0 || shape == QLatin1String("text");
    const bool noFill = fill.alpha() == 0 || shape == QLatin1String("text") ||
                        (shape == QLatin1String("path") && !props.value(QStringLiteral("closed")).toBool());
    cell(w, QStringLiteral("LineWeight"), num(props.value(QStringLiteral("line_width")).toDouble(1.2) / kPx),
         QStringLiteral("PT"));
    cell(w, QStringLiteral("LineColor"), line.name().toUpper());
    cell(w, QStringLiteral("LinePattern"),
         noLine ? QStringLiteral("0")
                : container ? QStringLiteral("2") : linePatternFor(props.value(QStringLiteral("line_pattern")).toString()));
    cell(w, QStringLiteral("FillForegnd"), fill.name().toUpper());
    cell(w, QStringLiteral("FillPattern"), noFill ? QStringLiteral("0") : QStringLiteral("1"));
    if (shape == QLatin1String("rounded"))
        cell(w, QStringLiteral("Rounding"), num(std::min(wIn, hIn) * 0.2));
    if (container) {
        cell(w, QStringLiteral("VerticalAlign"), QStringLiteral("0")); // header text at the top
    }

    // Text format.
    w.writeStartElement(kNs, QStringLiteral("Section"));
    w.writeAttribute(QStringLiteral("N"), QStringLiteral("Character"));
    w.writeStartElement(kNs, QStringLiteral("Row"));
    w.writeAttribute(QStringLiteral("IX"), QStringLiteral("0"));
    const QString family = props.value(QStringLiteral("font_family")).toString();
    if (!family.isEmpty())
        cell(w, QStringLiteral("Font"), family);
    QColor textColor = QColor::fromString(props.value(QStringLiteral("text_color")).toString());
    if (!textColor.isValid())
        textColor = QColor(0x1E, 0x29, 0x3B);
    cell(w, QStringLiteral("Color"), textColor.name().toUpper());
    int style = 0;
    if (props.value(QStringLiteral("bold")).toBool())
        style |= 1;
    if (props.value(QStringLiteral("italic")).toBool())
        style |= 2;
    if (props.value(QStringLiteral("underline")).toBool())
        style |= 4;
    cell(w, QStringLiteral("Style"), QString::number(style));
    cell(w, QStringLiteral("Size"), num(props.value(QStringLiteral("font_size")).toDouble(9.0) / 72.0),
         QStringLiteral("PT"));
    w.writeEndElement();
    w.writeEndElement();

    // Our identity + exact properties (for lossless re-import).
    w.writeStartElement(kNs, QStringLiteral("Section"));
    w.writeAttribute(QStringLiteral("N"), QStringLiteral("User"));
    userRow(w, QStringLiteral("NtsmId"), uuid);
    userRow(w, QStringLiteral("NtsmShape"), shape);
    if (!parentUuid.isEmpty())
        userRow(w, QStringLiteral("NtsmParent"), parentUuid);
    QJsonObject keep = props;
    for (const char* k : {"x", "y", "width", "height", "label", "data"})
        keep.remove(QLatin1String(k));
    userRow(w, QStringLiteral("NtsmJson"), QString::fromUtf8(QJsonDocument(keep).toJson(QJsonDocument::Compact)));
    if (container)
        userRow(w, QStringLiteral("msvStructureType"), QStringLiteral("Container"));
    w.writeEndElement();

    writeShapeData(w, props.value(QStringLiteral("data")).toObject());

    // Geometry (relative 0..1 of the box, y up).
    w.writeStartElement(kNs, QStringLiteral("Section"));
    w.writeAttribute(QStringLiteral("N"), QStringLiteral("Geometry"));
    w.writeAttribute(QStringLiteral("IX"), QStringLiteral("0"));
    cell(w, QStringLiteral("NoFill"), noFill ? QStringLiteral("1") : QStringLiteral("0"));
    cell(w, QStringLiteral("NoLine"), noLine ? QStringLiteral("1") : QStringLiteral("0"));
    cell(w, QStringLiteral("NoShow"), QStringLiteral("0"));
    cell(w, QStringLiteral("NoSnap"), QStringLiteral("0"));
    if (shape == QLatin1String("ellipse")) {
        geomRow(w, 1, QStringLiteral("Ellipse"),
                {{QStringLiteral("X"), wIn / 2}, {QStringLiteral("Y"), hIn / 2}, {QStringLiteral("A"), wIn},
                 {QStringLiteral("B"), hIn / 2}, {QStringLiteral("C"), wIn / 2}, {QStringLiteral("D"), hIn}});
    } else if (shape == QLatin1String("diamond")) {
        const QList<QPointF> pts{{0.5, 0}, {1, 0.5}, {0.5, 1}, {0, 0.5}, {0.5, 0}};
        for (int i = 0; i < pts.size(); ++i)
            geomRow(w, i + 1, i == 0 ? QStringLiteral("RelMoveTo") : QStringLiteral("RelLineTo"),
                    {{QStringLiteral("X"), pts[i].x()}, {QStringLiteral("Y"), pts[i].y()}});
    } else if (shape == QLatin1String("path")) {
        const QJsonArray pts = props.value(QStringLiteral("points")).toArray();
        int ix = 1;
        for (const QJsonValue& v : pts) {
            const QJsonArray xy = v.toArray();
            geomRow(w, ix, ix == 1 ? QStringLiteral("RelMoveTo") : QStringLiteral("RelLineTo"),
                    {{QStringLiteral("X"), xy.at(0).toDouble()}, {QStringLiteral("Y"), 1.0 - xy.at(1).toDouble()}});
            ++ix;
        }
        if (props.value(QStringLiteral("closed")).toBool() && !pts.isEmpty()) {
            const QJsonArray xy = pts.first().toArray();
            geomRow(w, ix, QStringLiteral("RelLineTo"),
                    {{QStringLiteral("X"), xy.at(0).toDouble()}, {QStringLiteral("Y"), 1.0 - xy.at(1).toDouble()}});
        }
    } else {
        const QList<QPointF> pts{{0, 0}, {1, 0}, {1, 1}, {0, 1}, {0, 0}};
        for (int i = 0; i < pts.size(); ++i)
            geomRow(w, i + 1, i == 0 ? QStringLiteral("RelMoveTo") : QStringLiteral("RelLineTo"),
                    {{QStringLiteral("X"), pts[i].x()}, {QStringLiteral("Y"), pts[i].y()}});
    }
    w.writeEndElement();

    if (!label.isEmpty())
        w.writeTextElement(kNs, QStringLiteral("Text"), label);
    w.writeEndElement(); // Shape
}

// 1-D connector glued to two shapes; `route` in scene px.
void writeConnectorShape(QXmlStreamWriter& w, int id, const ObjectRecord& e, QPolygonF route, const PageFrame& page)
{
    if (route.size() < 2)
        return;
    QPolygonF pts; // page inches
    for (const QPointF& p : route)
        pts.append(QPointF(page.x(p.x()), page.y(p.y())));
    const QPointF b = pts.first(), en = pts.last();
    const QPointF pin = (b + en) / 2;
    qreal len = QLineF(b, en).length();
    if (len < 1e-6)
        len = 1e-6;
    const qreal angle = std::atan2(en.y() - b.y(), en.x() - b.x());
    const qreal c = std::cos(angle), s = std::sin(angle);
    auto local = [&](const QPointF& p) {
        const QPointF r = p - pin;
        return QPointF(r.x() * c + r.y() * s + len / 2, -r.x() * s + r.y() * c);
    };
    const QJsonObject& props = e.properties;
    const QString label = props.value(QStringLiteral("label")).toString();
    w.writeStartElement(kNs, QStringLiteral("Shape"));
    w.writeAttribute(QStringLiteral("ID"), QString::number(id));
    w.writeAttribute(QStringLiteral("NameU"), QStringLiteral("Dynamic connector.%1").arg(id));
    w.writeAttribute(QStringLiteral("Name"), QStringLiteral("Dynamic connector.%1").arg(id));
    w.writeAttribute(QStringLiteral("Type"), QStringLiteral("Shape"));
    w.writeAttribute(QStringLiteral("LineStyle"), QStringLiteral("0"));
    w.writeAttribute(QStringLiteral("FillStyle"), QStringLiteral("0"));
    w.writeAttribute(QStringLiteral("TextStyle"), QStringLiteral("0"));
    cell(w, QStringLiteral("PinX"), num(pin.x()));
    cell(w, QStringLiteral("PinY"), num(pin.y()));
    cell(w, QStringLiteral("Width"), num(len));
    cell(w, QStringLiteral("Height"), QStringLiteral("0"));
    cell(w, QStringLiteral("LocPinX"), num(len / 2), QString(), QStringLiteral("Width*0.5"));
    cell(w, QStringLiteral("LocPinY"), QStringLiteral("0"));
    cell(w, QStringLiteral("Angle"), num(angle));
    cell(w, QStringLiteral("BeginX"), num(b.x()));
    cell(w, QStringLiteral("BeginY"), num(b.y()));
    cell(w, QStringLiteral("EndX"), num(en.x()));
    cell(w, QStringLiteral("EndY"), num(en.y()));
    cell(w, QStringLiteral("ObjType"), QStringLiteral("2"));
    QColor line = QColor::fromString(props.value(QStringLiteral("line_color")).toString());
    if (!line.isValid())
        line = QColor(0x33, 0x41, 0x55);
    cell(w, QStringLiteral("LineWeight"), num(props.value(QStringLiteral("line_width")).toDouble(2.0) / kPx),
         QStringLiteral("PT"));
    cell(w, QStringLiteral("LineColor"), line.name().toUpper());
    cell(w, QStringLiteral("LinePattern"), linePatternFor(props.value(QStringLiteral("line_pattern")).toString()));
    cell(w, QStringLiteral("BeginArrow"), arrowFor(props.value(QStringLiteral("begin_arrow")).toString()));
    cell(w, QStringLiteral("EndArrow"),
         arrowFor(props.value(QStringLiteral("end_arrow")).toString(QStringLiteral("arrow"))));
    cell(w, QStringLiteral("FillPattern"), QStringLiteral("0"));

    w.writeStartElement(kNs, QStringLiteral("Section"));
    w.writeAttribute(QStringLiteral("N"), QStringLiteral("User"));
    userRow(w, QStringLiteral("NtsmId"), e.id);
    userRow(w, QStringLiteral("NtsmSrcPort"), e.endpoints.sourcePort);
    userRow(w, QStringLiteral("NtsmDstPort"), e.endpoints.targetPort);
    QJsonObject keep = props;
    keep.remove(QStringLiteral("label"));
    userRow(w, QStringLiteral("NtsmJson"), QString::fromUtf8(QJsonDocument(keep).toJson(QJsonDocument::Compact)));
    w.writeEndElement();

    w.writeStartElement(kNs, QStringLiteral("Section"));
    w.writeAttribute(QStringLiteral("N"), QStringLiteral("Geometry"));
    w.writeAttribute(QStringLiteral("IX"), QStringLiteral("0"));
    cell(w, QStringLiteral("NoFill"), QStringLiteral("1"));
    cell(w, QStringLiteral("NoLine"), QStringLiteral("0"));
    for (int i = 0; i < pts.size(); ++i) {
        const QPointF l = local(pts[i]);
        geomRow(w, i + 1, i == 0 ? QStringLiteral("MoveTo") : QStringLiteral("LineTo"),
                {{QStringLiteral("X"), l.x()}, {QStringLiteral("Y"), l.y()}});
    }
    w.writeEndElement();
    if (!label.isEmpty())
        w.writeTextElement(kNs, QStringLiteral("Text"), label);
    w.writeEndElement();
}

void startContents(QXmlStreamWriter& w, const QString& root)
{
    w.writeDefaultNamespace(kNs);
    w.writeNamespace(kNsR, QStringLiteral("r"));
    w.writeStartElement(kNs, root);
    w.writeAttribute(QStringLiteral("xml:space"), QStringLiteral("preserve"));
}

} // namespace

VisioKind visioKindForSuffix(const QString& suffix)
{
    const QString s = suffix.toLower();
    if (s == QLatin1String("vsdx"))
        return VisioKind::Drawing;
    if (s == QLatin1String("vsdm"))
        return VisioKind::DrawingMacro;
    if (s == QLatin1String("vstx"))
        return VisioKind::Template;
    if (s == QLatin1String("vstm"))
        return VisioKind::TemplateMacro;
    if (s == QLatin1String("vssx"))
        return VisioKind::Stencil;
    if (s == QLatin1String("vssm"))
        return VisioKind::StencilMacro;
    return VisioKind::Unknown;
}

bool isVisioStencil(VisioKind kind) { return kind == VisioKind::Stencil || kind == VisioKind::StencilMacro; }

bool writeVisioDrawing(const QString& path, VisioKind kind, const QVector<ObjectRecord>& records,
                       const QHash<QString, QPolygonF>& routes, QString* error)
{
    if (kind == VisioKind::Unknown || isVisioStencil(kind)) {
        if (error)
            *error = QStringLiteral("not a Visio drawing or template type");
        return false;
    }
    QHash<QString, const ObjectRecord*> byId;
    for (const ObjectRecord& r : records)
        byId.insert(r.id, &r);
    QHash<QString, QRectF> abs;
    QRectF bounds;
    for (const ObjectRecord& r : records) {
        if (r.isEdge())
            continue;
        const QRectF a = absoluteRect(byId, r);
        abs.insert(r.id, a);
        bounds |= a;
    }
    for (auto it = routes.constBegin(); it != routes.constEnd(); ++it)
        bounds |= it.value().boundingRect();
    if (bounds.isNull())
        bounds = QRectF(0, 0, 8.5 * kPx, 11 * kPx);
    bounds.adjust(-kPx / 2, -kPx / 2, kPx / 2, kPx / 2);
    PageFrame page;
    page.origin = bounds.topLeft();
    page.heightIn = bounds.height() / kPx;
    const qreal widthIn = bounds.width() / kPx;

    // Shapes: containers (outermost first), then nodes, then connectors.
    QVector<const ObjectRecord*> nodes;
    for (const ObjectRecord& r : orderForCreate(records))
        if (!r.isEdge())
            nodes.append(byId.value(r.id));
    std::stable_sort(nodes.begin(), nodes.end(), [](const ObjectRecord* a, const ObjectRecord* b) {
        return a->isContainer() && !b->isContainer();
    });
    QHash<QString, int> sheet;
    int nextId = 1;
    Xml page1;
    startContents(page1.w, QStringLiteral("PageContents"));
    page1.w.writeStartElement(kNs, QStringLiteral("Shapes"));
    for (const ObjectRecord* r : std::as_const(nodes)) {
        sheet.insert(r->id, nextId);
        writeNodeShape(page1.w, nextId++, r->id, r->parentId, r->isContainer(), r->properties, abs.value(r->id), page);
    }
    QVector<std::tuple<int, int, int>> connects; // connector, source sheet, target sheet
    for (const ObjectRecord& r : records) {
        if (!r.isEdge() || !sheet.contains(r.endpoints.sourceNodeId) || !sheet.contains(r.endpoints.targetNodeId))
            continue;
        QPolygonF route = routes.value(r.id);
        if (route.size() < 2)
            route = QPolygonF{abs.value(r.endpoints.sourceNodeId).center(), abs.value(r.endpoints.targetNodeId).center()};
        const int id = nextId++;
        writeConnectorShape(page1.w, id, r, route, page);
        connects.append({id, sheet.value(r.endpoints.sourceNodeId), sheet.value(r.endpoints.targetNodeId)});
    }
    page1.w.writeEndElement(); // Shapes
    if (!connects.isEmpty()) {
        page1.w.writeStartElement(kNs, QStringLiteral("Connects"));
        for (const auto& [c, s, t] : connects) {
            for (int end = 0; end < 2; ++end) {
                page1.w.writeStartElement(kNs, QStringLiteral("Connect"));
                page1.w.writeAttribute(QStringLiteral("FromSheet"), QString::number(c));
                page1.w.writeAttribute(QStringLiteral("FromCell"), end == 0 ? QStringLiteral("BeginX") : QStringLiteral("EndX"));
                page1.w.writeAttribute(QStringLiteral("FromPart"), end == 0 ? QStringLiteral("9") : QStringLiteral("12"));
                page1.w.writeAttribute(QStringLiteral("ToSheet"), QString::number(end == 0 ? s : t));
                page1.w.writeAttribute(QStringLiteral("ToCell"), QStringLiteral("PinX"));
                page1.w.writeAttribute(QStringLiteral("ToPart"), QStringLiteral("3"));
                page1.w.writeEndElement();
            }
        }
        page1.w.writeEndElement();
    }
    page1.w.writeEndElement(); // PageContents

    Xml pages;
    startContents(pages.w, QStringLiteral("Pages"));
    pages.w.writeStartElement(kNs, QStringLiteral("Page"));
    pages.w.writeAttribute(QStringLiteral("ID"), QStringLiteral("0"));
    pages.w.writeAttribute(QStringLiteral("NameU"), QStringLiteral("Page-1"));
    pages.w.writeAttribute(QStringLiteral("Name"), QStringLiteral("Page-1"));
    pages.w.writeStartElement(kNs, QStringLiteral("PageSheet"));
    pages.w.writeAttribute(QStringLiteral("LineStyle"), QStringLiteral("0"));
    pages.w.writeAttribute(QStringLiteral("FillStyle"), QStringLiteral("0"));
    pages.w.writeAttribute(QStringLiteral("TextStyle"), QStringLiteral("0"));
    cell(pages.w, QStringLiteral("PageWidth"), num(widthIn));
    cell(pages.w, QStringLiteral("PageHeight"), num(page.heightIn));
    cell(pages.w, QStringLiteral("ShdwOffsetX"), QStringLiteral("0.125"));
    cell(pages.w, QStringLiteral("ShdwOffsetY"), QStringLiteral("-0.125"));
    cell(pages.w, QStringLiteral("PageScale"), QStringLiteral("1"), QStringLiteral("IN"));
    cell(pages.w, QStringLiteral("DrawingScale"), QStringLiteral("1"), QStringLiteral("IN"));
    cell(pages.w, QStringLiteral("DrawingSizeType"), QStringLiteral("3"));
    cell(pages.w, QStringLiteral("DrawingScaleType"), QStringLiteral("0"));
    cell(pages.w, QStringLiteral("InhibitSnap"), QStringLiteral("0"));
    cell(pages.w, QStringLiteral("PageLockReplace"), QStringLiteral("0"), QStringLiteral("BOOL"));
    cell(pages.w, QStringLiteral("PageLockDuplicate"), QStringLiteral("0"), QStringLiteral("BOOL"));
    cell(pages.w, QStringLiteral("UIVisibility"), QStringLiteral("0"));
    cell(pages.w, QStringLiteral("ShdwType"), QStringLiteral("0"));
    cell(pages.w, QStringLiteral("ShdwObliqueAngle"), QStringLiteral("0"));
    cell(pages.w, QStringLiteral("ShdwScaleFactor"), QStringLiteral("1"));
    cell(pages.w, QStringLiteral("DrawingResizeType"), QStringLiteral("1"));
    cell(pages.w, QStringLiteral("PageShapeSplit"), QStringLiteral("1"));
    pages.w.writeEndElement(); // PageSheet
    pages.w.writeStartElement(kNs, QStringLiteral("Rel"));
    pages.w.writeAttribute(kNsR, QStringLiteral("id"), QStringLiteral("rId1"));
    pages.w.writeEndElement();
    pages.w.writeEndElement(); // Page
    pages.w.writeEndElement(); // Pages

    const QString title = QFileInfo(path).completeBaseName();
    ZipEntries files{
        {QStringLiteral("[Content_Types].xml"), contentTypesXml(kind, true, 0)},
        {QStringLiteral("_rels/.rels"),
         relsXml({{QStringLiteral("rId1"), kRelDocument, QStringLiteral("visio/document.xml")},
                  {QStringLiteral("rId2"), kRelCore, QStringLiteral("docProps/core.xml")},
                  {QStringLiteral("rId3"), kRelApp, QStringLiteral("docProps/app.xml")}})},
        {QStringLiteral("docProps/core.xml"), coreXml(title)},
        {QStringLiteral("docProps/app.xml"), appXml()},
        {QStringLiteral("visio/document.xml"), documentXml()},
        {QStringLiteral("visio/_rels/document.xml.rels"),
         relsXml({{QStringLiteral("rId1"), kRelPages, QStringLiteral("pages/pages.xml")}})},
        {QStringLiteral("visio/pages/pages.xml"), pages.done()},
        {QStringLiteral("visio/pages/_rels/pages.xml.rels"),
         relsXml({{QStringLiteral("rId1"), kRelPage, QStringLiteral("page1.xml")}})},
        {QStringLiteral("visio/pages/page1.xml"), page1.done()},
    };
    return writeZip(path, files, error);
}

bool writeVisioStencil(const QString& path, VisioKind kind, const StencilCategory& category, QString* error)
{
    if (!isVisioStencil(kind)) {
        if (error)
            *error = QStringLiteral("not a Visio stencil type");
        return false;
    }
    ZipEntries files;
    Xml masters;
    startContents(masters.w, QStringLiteral("Masters"));
    QList<std::tuple<QString, QString, QString>> masterRels;
    int n = 0;
    for (const StencilItem& item : category.items) {
        ++n;
        const qreal wIn = item.width / kPx, hIn = item.height / kPx;
        masters.w.writeStartElement(kNs, QStringLiteral("Master"));
        masters.w.writeAttribute(QStringLiteral("ID"), QString::number(n + 1));
        masters.w.writeAttribute(QStringLiteral("NameU"), item.name);
        masters.w.writeAttribute(QStringLiteral("Name"), item.name);
        masters.w.writeAttribute(QStringLiteral("Prompt"), QString());
        masters.w.writeAttribute(QStringLiteral("IconSize"), QStringLiteral("1"));
        masters.w.writeAttribute(QStringLiteral("AlignName"), QStringLiteral("2"));
        masters.w.writeAttribute(QStringLiteral("MatchByName"), QStringLiteral("0"));
        masters.w.writeAttribute(QStringLiteral("IconUpdate"), QStringLiteral("1"));
        const QString guid = QUuid::createUuid().toString(QUuid::WithBraces).toUpper();
        masters.w.writeAttribute(QStringLiteral("UniqueID"), guid);
        masters.w.writeAttribute(QStringLiteral("BaseID"), guid);
        masters.w.writeAttribute(QStringLiteral("PatternFlags"), QStringLiteral("0"));
        masters.w.writeAttribute(QStringLiteral("Hidden"), QStringLiteral("0"));
        masters.w.writeStartElement(kNs, QStringLiteral("PageSheet"));
        masters.w.writeAttribute(QStringLiteral("LineStyle"), QStringLiteral("0"));
        masters.w.writeAttribute(QStringLiteral("FillStyle"), QStringLiteral("0"));
        masters.w.writeAttribute(QStringLiteral("TextStyle"), QStringLiteral("0"));
        cell(masters.w, QStringLiteral("PageWidth"), num(wIn));
        cell(masters.w, QStringLiteral("PageHeight"), num(hIn));
        cell(masters.w, QStringLiteral("PageScale"), QStringLiteral("1"), QStringLiteral("IN"));
        cell(masters.w, QStringLiteral("DrawingScale"), QStringLiteral("1"), QStringLiteral("IN"));
        masters.w.writeEndElement();
        masters.w.writeStartElement(kNs, QStringLiteral("Rel"));
        masters.w.writeAttribute(kNsR, QStringLiteral("id"), QStringLiteral("rId%1").arg(n));
        masters.w.writeEndElement();
        masters.w.writeEndElement(); // Master
        masterRels.append({QStringLiteral("rId%1").arg(n), kRelMaster, QStringLiteral("master%1.xml").arg(n)});

        Xml content;
        startContents(content.w, QStringLiteral("MasterContents"));
        content.w.writeStartElement(kNs, QStringLiteral("Shapes"));
        QJsonObject props = item.style;
        props.insert(QStringLiteral("shape"), item.shape);
        props.insert(QStringLiteral("label"), QString());
        props.insert(QStringLiteral("data"), item.properties);
        PageFrame frame;
        frame.heightIn = hIn;
        writeNodeShape(content.w, 5, item.id, QString(), item.shape == QLatin1String("container"), props,
                       QRectF(0, 0, item.width, item.height), frame);
        content.w.writeEndElement();
        content.w.writeEndElement();
        files.append({QStringLiteral("visio/masters/master%1.xml").arg(n), content.done()});
    }
    masters.w.writeEndElement();
    files.prepend({QStringLiteral("visio/masters/_rels/masters.xml.rels"), relsXml(masterRels)});
    files.prepend({QStringLiteral("visio/masters/masters.xml"), masters.done()});
    files.prepend({QStringLiteral("visio/_rels/document.xml.rels"),
                   relsXml({{QStringLiteral("rId1"), kRelMasters, QStringLiteral("masters/masters.xml")}})});
    files.prepend({QStringLiteral("visio/document.xml"), documentXml()});
    files.prepend({QStringLiteral("docProps/app.xml"), appXml()});
    files.prepend({QStringLiteral("docProps/core.xml"), coreXml(category.name)});
    files.prepend({QStringLiteral("_rels/.rels"),
                   relsXml({{QStringLiteral("rId1"), kRelDocument, QStringLiteral("visio/document.xml")},
                            {QStringLiteral("rId2"), kRelCore, QStringLiteral("docProps/core.xml")},
                            {QStringLiteral("rId3"), kRelApp, QStringLiteral("docProps/app.xml")}})});
    files.prepend({QStringLiteral("[Content_Types].xml"), contentTypesXml(kind, false, n)});
    return writeZip(path, files, error);
}

// ===========================================================================
// Reader
// ===========================================================================

namespace {

struct VRow {
    QString name; // N (named rows: Property, User)
    QString type; // T (geometry rows)
    int ix = -1;
    QHash<QString, QString> cells;
};

struct VSection {
    QString name;
    int ix = 0;
    QHash<QString, QString> cells; // section-level cells (Geometry NoFill/NoLine/NoShow)
    QVector<VRow> rows;
};

struct VShape {
    int id = 0;
    QString type; // Shape | Group | Guide | Foreign
    int master = -1;
    int masterShape = -1;
    QString nameU, name;
    QHash<QString, QString> cells;
    QVector<VSection> sections;
    QString text;
    bool hasText = false;
    QVector<VShape> subs;
};

struct VMaster {
    QString nameU, name;
    QVector<VShape> shapes;
    QHash<int, const VShape*> byId;
};

QString resolvePart(const QString& baseDir, QString target)
{
    if (target.startsWith(QLatin1Char('/')))
        return target.mid(1);
    QStringList parts = baseDir.isEmpty() ? QStringList() : baseDir.split(QLatin1Char('/'));
    for (const QString& p : target.split(QLatin1Char('/'))) {
        if (p == QLatin1String(".."))
            parts.removeLast();
        else if (p != QLatin1String("."))
            parts.append(p);
    }
    return parts.join(QLatin1Char('/'));
}

QString dirOf(const QString& part)
{
    const qsizetype i = part.lastIndexOf(QLatin1Char('/'));
    return i < 0 ? QString() : part.left(i);
}

QString relsOf(const QString& part)
{
    const qsizetype i = part.lastIndexOf(QLatin1Char('/'));
    return (i < 0 ? QString() : part.left(i + 1)) + QStringLiteral("_rels/") + part.mid(i + 1) + QStringLiteral(".rels");
}

// rId -> (type, absolute part path)
QHash<QString, QPair<QString, QString>> readRels(const ZipReader& zip, const QString& part)
{
    QHash<QString, QPair<QString, QString>> out;
    QXmlStreamReader x(zip.read(relsOf(part)));
    const QString base = dirOf(part);
    while (!x.atEnd()) {
        x.readNext();
        if (!x.isStartElement() || x.name() != QLatin1String("Relationship"))
            continue;
        const auto a = x.attributes();
        if (a.value(QLatin1String("TargetMode")) != QLatin1String("External"))
            out.insert(a.value(QLatin1String("Id")).toString(),
                       {a.value(QLatin1String("Type")).toString(),
                        resolvePart(base, a.value(QLatin1String("Target")).toString())});
    }
    return out;
}

QString relTarget(const QHash<QString, QPair<QString, QString>>& rels, const QString& typeSuffix)
{
    for (const auto& v : rels)
        if (v.first.endsWith(typeSuffix))
            return v.second;
    return {};
}

void readCellAttrs(const QXmlStreamAttributes& a, QHash<QString, QString>* cells)
{
    cells->insert(a.value(QLatin1String("N")).toString(), a.value(QLatin1String("V")).toString());
}

// Reads a <Shape> element (the reader is positioned on its start tag).
VShape readShape(QXmlStreamReader& x)
{
    VShape s;
    const auto a = x.attributes();
    s.id = a.value(QLatin1String("ID")).toInt();
    s.type = a.value(QLatin1String("Type")).toString();
    if (a.hasAttribute(QLatin1String("Master")))
        s.master = a.value(QLatin1String("Master")).toInt();
    if (a.hasAttribute(QLatin1String("MasterShape")))
        s.masterShape = a.value(QLatin1String("MasterShape")).toInt();
    s.nameU = a.value(QLatin1String("NameU")).toString();
    s.name = a.value(QLatin1String("Name")).toString();
    while (x.readNextStartElement()) {
        const auto n = x.name();
        if (n == QLatin1String("Cell")) {
            readCellAttrs(x.attributes(), &s.cells);
            x.skipCurrentElement();
        } else if (n == QLatin1String("Section")) {
            VSection sec;
            sec.name = x.attributes().value(QLatin1String("N")).toString();
            sec.ix = x.attributes().value(QLatin1String("IX")).toInt();
            while (x.readNextStartElement()) {
                if (x.name() == QLatin1String("Row")) {
                    VRow row;
                    const auto ra = x.attributes();
                    row.name = ra.value(QLatin1String("N")).toString();
                    row.type = ra.value(QLatin1String("T")).toString();
                    row.ix = ra.hasAttribute(QLatin1String("IX")) ? ra.value(QLatin1String("IX")).toInt() : -1;
                    while (x.readNextStartElement()) {
                        if (x.name() == QLatin1String("Cell"))
                            readCellAttrs(x.attributes(), &row.cells);
                        x.skipCurrentElement();
                    }
                    sec.rows.append(row);
                } else if (x.name() == QLatin1String("Cell")) {
                    readCellAttrs(x.attributes(), &sec.cells);
                    x.skipCurrentElement();
                } else {
                    x.skipCurrentElement();
                }
            }
            s.sections.append(sec);
        } else if (n == QLatin1String("Text")) {
            s.hasText = true;
            QString t;
            int depth = 1;
            while (depth > 0 && !x.atEnd()) {
                x.readNext();
                if (x.isStartElement())
                    ++depth;
                else if (x.isEndElement())
                    --depth;
                else if (x.isCharacters())
                    t += x.text();
            }
            s.text = t;
        } else if (n == QLatin1String("Shapes")) {
            while (x.readNextStartElement()) {
                if (x.name() == QLatin1String("Shape"))
                    s.subs.append(readShape(x));
                else
                    x.skipCurrentElement();
            }
        } else {
            x.skipCurrentElement();
        }
    }
    return s;
}

QVector<VShape> readShapesPart(const QByteArray& xml, QVector<std::tuple<int, QString, int>>* connects)
{
    QVector<VShape> shapes;
    QXmlStreamReader x(xml);
    if (!x.readNextStartElement())
        return shapes;
    while (x.readNextStartElement()) {
        if (x.name() == QLatin1String("Shapes")) {
            while (x.readNextStartElement()) {
                if (x.name() == QLatin1String("Shape"))
                    shapes.append(readShape(x));
                else
                    x.skipCurrentElement();
            }
        } else if (x.name() == QLatin1String("Connects") && connects) {
            while (x.readNextStartElement()) {
                if (x.name() == QLatin1String("Connect")) {
                    const auto a = x.attributes();
                    connects->append({a.value(QLatin1String("FromSheet")).toInt(),
                                      a.value(QLatin1String("FromCell")).toString(),
                                      a.value(QLatin1String("ToSheet")).toInt()});
                }
                x.skipCurrentElement();
            }
        } else {
            x.skipCurrentElement();
        }
    }
    return shapes;
}

void indexShapes(const QVector<VShape>& shapes, QHash<int, const VShape*>* byId)
{
    for (const VShape& s : shapes) {
        byId->insert(s.id, &s);
        indexShapes(s.subs, byId);
    }
}

// Effective view of a shape: own values, then its master's.
class Eff {
public:
    Eff(const VShape* s, const VShape* base)
        : m_s(s)
        , m_b(base)
    {
    }
    QString cell(const QString& n, const QString& fallback = QString()) const
    {
        if (m_s->cells.contains(n))
            return m_s->cells.value(n);
        if (m_b && m_b->cells.contains(n))
            return m_b->cells.value(n);
        return fallback;
    }
    qreal num(const QString& n, qreal fallback = 0) const
    {
        bool ok = false;
        const qreal v = cell(n).toDouble(&ok);
        return ok ? v : fallback;
    }
    bool has(const QString& n) const { return m_s->cells.contains(n) || (m_b && m_b->cells.contains(n)); }
    QString text() const
    {
        if (m_s->hasText)
            return m_s->text;
        return m_b ? m_b->text : QString();
    }
    // Named rows of a section (own rows override the master's by name).
    QVector<VRow> rows(const QString& section) const
    {
        QVector<VRow> out;
        QSet<QString> seen;
        auto add = [&](const VShape* sh) {
            if (!sh)
                return;
            for (const VSection& sec : sh->sections) {
                if (sec.name != section)
                    continue;
                for (const VRow& r : sec.rows) {
                    if (seen.contains(r.name))
                        continue;
                    seen.insert(r.name);
                    out.append(r);
                }
            }
        };
        add(m_s);
        add(m_b);
        return out;
    }
    QString user(const QString& row) const
    {
        for (const VRow& r : rows(QStringLiteral("User")))
            if (r.name == row)
                return r.cells.value(QStringLiteral("Value"));
        return {};
    }
    // Geometry sections (own if any, else the master's).
    QVector<VSection> geometry() const
    {
        QVector<VSection> out;
        for (const VSection& sec : m_s->sections)
            if (sec.name == QLatin1String("Geometry"))
                out.append(sec);
        if (out.isEmpty() && m_b)
            for (const VSection& sec : m_b->sections)
                if (sec.name == QLatin1String("Geometry"))
                    out.append(sec);
        return out;
    }
    QString charCell(const QString& n) const
    {
        for (const VShape* sh : {m_s, m_b}) {
            if (!sh)
                continue;
            for (const VSection& sec : sh->sections)
                if (sec.name == QLatin1String("Character"))
                    for (const VRow& r : sec.rows)
                        if ((r.ix == 0 || r.ix == -1) && r.cells.contains(n))
                            return r.cells.value(n);
        }
        return {};
    }

private:
    const VShape* m_s;
    const VShape* m_b;
};

QColor visioColor(const QString& v)
{
    if (v.startsWith(QLatin1Char('#')))
        return QColor::fromString(v);
    static const QColor idx[] = {QColor(0, 0, 0),       QColor(255, 255, 255), QColor(255, 0, 0),
                                 QColor(0, 255, 0),     QColor(0, 0, 255),     QColor(255, 255, 0),
                                 QColor(255, 0, 255),   QColor(0, 255, 255),   QColor(128, 0, 0),
                                 QColor(0, 128, 0),     QColor(0, 0, 128),     QColor(128, 128, 0),
                                 QColor(128, 0, 128),   QColor(0, 128, 128),   QColor(192, 192, 192),
                                 QColor(230, 230, 230), QColor(205, 205, 205), QColor(179, 179, 179),
                                 QColor(154, 154, 154), QColor(128, 128, 128), QColor(102, 102, 102),
                                 QColor(77, 77, 77),    QColor(51, 51, 51),    QColor(26, 26, 26)};
    bool ok = false;
    const int i = v.toInt(&ok);
    if (ok && i >= 0 && i < 24)
        return idx[i];
    return {};
}

QString basicFromName(const QString& name)
{
    const QString n = name.toLower();
    if (n.startsWith(QLatin1String("rounded")))
        return QStringLiteral("rounded");
    if (n.startsWith(QLatin1String("rectangle")) || n.startsWith(QLatin1String("square")) ||
        n.startsWith(QLatin1String("process")))
        return QStringLiteral("rectangle");
    if (n.startsWith(QLatin1String("ellipse")) || n.startsWith(QLatin1String("circle")) ||
        n.startsWith(QLatin1String("start/end")))
        return QStringLiteral("ellipse");
    if (n.startsWith(QLatin1String("diamond")) || n.startsWith(QLatin1String("decision")))
        return QStringLiteral("diamond");
    if (n.startsWith(QLatin1String("text")))
        return QStringLiteral("text");
    return {};
}

// A drawing being converted.
class DrawingReader {
public:
    DrawingReader(const ZipReader& zip, ImportedDiagram* out)
        : m_zip(zip)
        , m_out(out)
    {
    }

    bool read(QString* error)
    {
        const auto pkg = readRels(m_zip, QString());
        // readRels("") reads "_rels/.rels"
        const QString doc = relTarget(pkg, QStringLiteral("/document"));
        if (doc.isEmpty() || !m_zip.contains(doc)) {
            if (error)
                *error = QStringLiteral("not a Visio 2013+ file (no visio/document.xml); old .vsd files must be "
                                        "saved as .vsdx in Visio first");
            return false;
        }
        const auto docRels = readRels(m_zip, doc);
        loadMasters(relTarget(docRels, QStringLiteral("/masters")));
        const QString pagesPart = relTarget(docRels, QStringLiteral("/pages"));
        if (pagesPart.isEmpty()) {
            if (error)
                *error = QStringLiteral("the file has no drawing pages (is it a stencil? use Import Stencil)");
            return false;
        }
        if (std::any_of(m_zip.entries().cbegin(), m_zip.entries().cend(),
                        [](const QString& e) { return e.endsWith(QLatin1String("vbaProject.bin")); }))
            m_out->warnings.append(QStringLiteral("the file contains macros (VBA); they were not imported and are never run"));
        readPages(pagesPart);
        finish();
        return true;
    }

private:
    struct PageInfo {
        QString part;
        qreal heightIn = 11;
        qreal widthIn = 8.5;
        bool background = false;
        QString name;
    };

    void loadMasters(const QString& part)
    {
        if (part.isEmpty())
            return;
        const auto rels = readRels(m_zip, part);
        QXmlStreamReader x(m_zip.read(part));
        while (!x.atEnd()) {
            x.readNext();
            if (!x.isStartElement() || x.name() != QLatin1String("Master"))
                continue;
            const int id = x.attributes().value(QLatin1String("ID")).toInt();
            VMaster m;
            m.nameU = x.attributes().value(QLatin1String("NameU")).toString();
            m.name = x.attributes().value(QLatin1String("Name")).toString();
            QString target;
            while (x.readNextStartElement()) {
                if (x.name() == QLatin1String("Rel"))
                    target = rels.value(x.attributes().value(kNsR, QLatin1String("id")).toString()).second;
                x.skipCurrentElement();
            }
            m_masters.insert(id, m);
            VMaster& stored = m_masters[id];
            if (!target.isEmpty())
                stored.shapes = readShapesPart(m_zip.read(target), nullptr);
        }
        for (auto it = m_masters.begin(); it != m_masters.end(); ++it)
            indexShapes(it->shapes, &it->byId);
    }

    void readPages(const QString& pagesPart)
    {
        const auto rels = readRels(m_zip, pagesPart);
        QVector<PageInfo> pages;
        QXmlStreamReader x(m_zip.read(pagesPart));
        while (!x.atEnd()) {
            x.readNext();
            if (!x.isStartElement() || x.name() != QLatin1String("Page"))
                continue;
            PageInfo p;
            p.background = x.attributes().value(QLatin1String("Background")) == QLatin1String("1");
            p.name = x.attributes().value(QLatin1String("NameU")).toString();
            while (x.readNextStartElement()) {
                if (x.name() == QLatin1String("PageSheet")) {
                    while (x.readNextStartElement()) {
                        if (x.name() == QLatin1String("Cell")) {
                            const auto a = x.attributes();
                            if (a.value(QLatin1String("N")) == QLatin1String("PageHeight"))
                                p.heightIn = a.value(QLatin1String("V")).toDouble();
                            else if (a.value(QLatin1String("N")) == QLatin1String("PageWidth"))
                                p.widthIn = a.value(QLatin1String("V")).toDouble();
                        }
                        x.skipCurrentElement();
                    }
                } else if (x.name() == QLatin1String("Rel")) {
                    p.part = rels.value(x.attributes().value(kNsR, QLatin1String("id")).toString()).second;
                    x.skipCurrentElement();
                } else {
                    x.skipCurrentElement();
                }
            }
            if (!p.part.isEmpty())
                pages.append(p);
        }
        int skippedBackgrounds = 0;
        for (const PageInfo& p : std::as_const(pages)) {
            if (p.background) {
                ++skippedBackgrounds;
                continue;
            }
            readPage(p);
            m_pageTop += p.heightIn * kPx + 200;
        }
        if (skippedBackgrounds)
            m_out->warnings.append(QStringLiteral("%1 background page(s) were skipped").arg(skippedBackgrounds));
    }

    const VShape* baseOf(const VShape& s, int inheritedMaster) const
    {
        if (s.master >= 0) {
            const auto m = m_masters.constFind(s.master);
            return m != m_masters.constEnd() && !m->shapes.isEmpty() ? &m->shapes.first() : nullptr;
        }
        if (s.masterShape >= 0 && inheritedMaster >= 0) {
            const auto m = m_masters.constFind(inheritedMaster);
            return m != m_masters.constEnd() ? m->byId.value(s.masterShape) : nullptr;
        }
        return nullptr;
    }

    // Local -> page transform of a shape (inches, y up), given its parent's.
    static QTransform localToParent(const Eff& e)
    {
        const qreal angle = e.num(QStringLiteral("Angle"));
        QTransform t;
        t.translate(e.num(QStringLiteral("PinX")), e.num(QStringLiteral("PinY")));
        t.rotateRadians(angle);
        if (e.num(QStringLiteral("FlipX")) != 0)
            t.scale(-1, 1);
        if (e.num(QStringLiteral("FlipY")) != 0)
            t.scale(1, -1);
        t.translate(-e.num(QStringLiteral("LocPinX"), e.num(QStringLiteral("Width")) / 2),
                    -e.num(QStringLiteral("LocPinY"), e.num(QStringLiteral("Height")) / 2));
        return t;
    }

    QPointF toScene(const QPointF& pageIn) const
    {
        return QPointF(pageIn.x() * kPx, m_pageTop + (m_pageHeightIn - pageIn.y()) * kPx);
    }

    // Geometry polygons in page inches.
    QVector<QPair<QPolygonF, bool>> geometryPolys(const Eff& e, const QTransform& toPage) const
    {
        QVector<QPair<QPolygonF, bool>> out;
        const qreal w = e.num(QStringLiteral("Width")), h = e.num(QStringLiteral("Height"));
        for (const VSection& sec : e.geometry()) {
            if (sec.cells.value(QStringLiteral("NoShow")) == QLatin1String("1"))
                continue;
            QPolygonF poly;
            QPointF cur;
            auto flush = [&] {
                if (poly.size() >= 2) {
                    const bool closed = poly.size() > 2 && QLineF(poly.first(), poly.last()).length() < 1e-6;
                    QPolygonF p = poly;
                    if (closed)
                        p.removeLast();
                    out.append({toPage.map(p), closed});
                }
                poly.clear();
            };
            QVector<VRow> rows = sec.rows;
            std::sort(rows.begin(), rows.end(), [](const VRow& a, const VRow& b) { return a.ix < b.ix; });
            for (const VRow& r : rows) {
                const qreal x = r.cells.value(QStringLiteral("X")).toDouble();
                const qreal y = r.cells.value(QStringLiteral("Y")).toDouble();
                const bool rel = r.type.startsWith(QLatin1String("Rel"));
                const QPointF p = rel ? QPointF(x * w, y * h) : QPointF(x, y);
                const QString t = rel ? r.type.mid(3) : r.type;
                if (t == QLatin1String("MoveTo")) {
                    flush();
                    poly.append(p);
                    cur = p;
                } else if (t == QLatin1String("LineTo") || t == QLatin1String("ArcTo") ||
                           t == QLatin1String("EllipticalArcTo") || t == QLatin1String("NURBSTo") ||
                           t == QLatin1String("SplineStart") || t == QLatin1String("SplineKnot") ||
                           t == QLatin1String("CubBezTo") || t == QLatin1String("QuadBezTo") ||
                           t == QLatin1String("PolylineTo")) {
                    if (poly.isEmpty())
                        poly.append(cur);
                    poly.append(p);
                    cur = p;
                } else if (t == QLatin1String("Ellipse")) {
                    flush();
                    const QPointF c = p;
                    const qreal ax = r.cells.value(QStringLiteral("A")).toDouble() - c.x();
                    const qreal dy = r.cells.value(QStringLiteral("D")).toDouble() - c.y();
                    QPolygonF ring;
                    for (int i = 0; i < 48; ++i) {
                        const qreal a = 2 * kPi * i / 48;
                        ring.append(QPointF(c.x() + ax * std::cos(a), c.y() + dy * std::sin(a)));
                    }
                    out.append({toPage.map(ring), true});
                } else if (t == QLatin1String("InfiniteLine")) {
                    // guides: ignore
                }
            }
            flush();
        }
        return out;
    }

    struct NodeOut {
        int recordIndex = -1;
        QRectF rect; // scene px, absolute
        QString ntsmParent;
        bool container = false;
    };

    void readPage(const PageInfo& page)
    {
        m_pageHeightIn = page.heightIn;
        QVector<std::tuple<int, QString, int>> connects;
        const QVector<VShape> shapes = readShapesPart(m_zip.read(page.part), &connects);
        m_sheetToNode.clear();
        m_pendingConnectors.clear();
        for (const VShape& s : shapes)
            convert(s, QTransform(), -1, -1);
        // Connectors: glued ends -> edges; otherwise lines.
        QHash<int, QPair<int, int>> glue; // connector sheet -> (begin sheet, end sheet)
        for (const auto& [from, cellName, to] : connects) {
            auto& g = glue[from];
            if (!g.first && !g.second)
                g = {-1, -1};
            if (cellName == QLatin1String("BeginX"))
                g.first = to;
            else if (cellName == QLatin1String("EndX"))
                g.second = to;
        }
        for (const Pending& p : std::as_const(m_pendingConnectors)) {
            const auto g = glue.value(p.sheet, {-1, -1});
            const int s = m_sheetToNode.value(g.first, -1), t = m_sheetToNode.value(g.second, -1);
            if (s >= 0 && t >= 0 && s != t)
                addEdge(p, s, t);
            else
                addLine(p);
        }
    }

    struct Pending {
        int sheet = 0;
        QPolygonF points; // scene px
        QString label;
        QJsonObject props;
        QString srcPort, dstPort, uuid;
    };

    void convert(const VShape& s, const QTransform& parentToPage, int inheritedMaster, int ownerNode)
    {
        if (s.type == QLatin1String("Guide"))
            return;
        if (s.type == QLatin1String("Foreign")) {
            ++m_foreign;
            return;
        }
        const VShape* base = baseOf(s, inheritedMaster);
        const Eff e(&s, base);
        const QTransform toPage = localToParent(e) * parentToPage;
        const int masterHere = s.master >= 0 ? s.master : inheritedMaster;

        // Sub-shapes of an imported master instance belong to that node (glue targets).
        if (ownerNode >= 0) {
            m_sheetToNode.insert(s.id, ownerNode);
            for (const VShape& sub : s.subs)
                convert(sub, toPage, masterHere, ownerNode);
            return;
        }

        const bool oneD = e.has(QStringLiteral("BeginX")) && e.has(QStringLiteral("EndX")) &&
                          (e.cell(QStringLiteral("ObjType")) == QLatin1String("2") ||
                           std::abs(e.num(QStringLiteral("Height"))) < 1e-9 || s.type != QLatin1String("Group"));
        if (oneD && s.subs.isEmpty()) {
            Pending p;
            p.sheet = s.id;
            const auto polys = geometryPolys(e, toPage);
            if (!polys.isEmpty() && polys.first().first.size() >= 2) {
                for (const QPointF& q : polys.first().first)
                    p.points.append(toScene(q));
            } else {
                p.points = {toScene(QPointF(e.num(QStringLiteral("BeginX")), e.num(QStringLiteral("BeginY")))),
                            toScene(QPointF(e.num(QStringLiteral("EndX")), e.num(QStringLiteral("EndY"))))};
            }
            p.label = e.text().trimmed();
            p.props = lineStyle(e, true);
            p.srcPort = e.user(QStringLiteral("NtsmSrcPort"));
            p.dstPort = e.user(QStringLiteral("NtsmDstPort"));
            const QJsonObject own = QJsonDocument::fromJson(e.user(QStringLiteral("NtsmJson")).toUtf8()).object();
            for (auto it = own.constBegin(); it != own.constEnd(); ++it)
                if (!p.props.contains(it.key()) || it.key() == QLatin1String("style"))
                    p.props.insert(it.key(), it.value());
            m_pendingConnectors.append(p);
            return;
        }

        const QString ntsmShape = e.user(QStringLiteral("NtsmShape"));
        const bool container = e.user(QStringLiteral("msvStructureType")).compare(QLatin1String("Container"),
                                                                                    Qt::CaseInsensitive) == 0 ||
                               ntsmShape == QLatin1String("container");
        const QString masterName = s.master >= 0 ? m_masters.value(s.master).nameU : QString();
        // Plain groups are flattened; master instances and our shapes are one node.
        if (s.type == QLatin1String("Group") && s.master < 0 && ntsmShape.isEmpty() && !container) {
            for (const VShape& sub : s.subs)
                convert(sub, toPage, masterHere, -1);
            return;
        }

        const qreal w = e.num(QStringLiteral("Width")), h = e.num(QStringLiteral("Height"));
        QPolygonF corners;
        for (const QPointF& c : {QPointF(0, 0), QPointF(w, 0), QPointF(w, h), QPointF(0, h)})
            corners.append(toScene(toPage.map(c)));
        QRectF rect = corners.boundingRect();
        QString text = e.text().trimmed();
        if (text.isEmpty()) // e.g. a Visio container's heading lives in a sub-shape
            text = subText(s, masterHere);

        QString shape = ntsmShape;
        if (shape.isEmpty() && container)
            shape = QStringLiteral("container");
        if (shape.isEmpty())
            shape = basicFromName(masterName.isEmpty() ? s.nameU : masterName);
        if (shape.isEmpty())
            shape = guessShape(masterName + QLatin1Char(' ') + s.nameU);
        QJsonArray pathPoints;
        bool closedPath = false;
        if (shape.isEmpty()) {
            const auto polys = geometryPolys(e, toPage);
            if (polys.isEmpty()) {
                if (text.isEmpty() && s.subs.isEmpty())
                    return; // nothing visible
                shape = text.isEmpty() ? QStringLiteral("rectangle") : QStringLiteral("text");
            } else if (polys.size() == 1 && isBoxLike(polys.first().first, toPage, w, h)) {
                shape = QStringLiteral("rectangle");
            } else if (polys.size() == 1 && polys.first().second && polys.first().first.size() == 48) {
                shape = QStringLiteral("ellipse");
            } else {
                // Free-form: the largest geometry path; points relative to the box.
                const auto best = std::max_element(polys.cbegin(), polys.cend(), [](const auto& a, const auto& b) {
                    return a.first.size() < b.first.size();
                });
                QPolygonF scene;
                for (const QPointF& q : best->first)
                    scene.append(toScene(q));
                rect = scene.boundingRect();
                if (rect.width() < 2)
                    rect.adjust(-1, 0, 1, 0);
                if (rect.height() < 2)
                    rect.adjust(0, -1, 0, 1);
                for (const QPointF& q : scene)
                    pathPoints.append(QJsonArray{(q.x() - rect.x()) / rect.width(), (q.y() - rect.y()) / rect.height()});
                closedPath = best->second;
                shape = QStringLiteral("path");
            }
        }
        if (rect.width() < 2)
            rect.setWidth(2);
        if (rect.height() < 2)
            rect.setHeight(2);

        ObjectRecord r;
        r.id = newObjectId();
        r.objectType = container ? kTypeContainer : kTypeNode;
        QJsonObject p = QJsonDocument::fromJson(e.user(QStringLiteral("NtsmJson")).toUtf8()).object();
        const bool ours = !ntsmShape.isEmpty();
        if (!ours) {
            const QJsonObject style = lineStyle(e, false);
            for (auto it = style.constBegin(); it != style.constEnd(); ++it)
                p.insert(it.key(), it.value());
        }
        p.insert(QStringLiteral("shape"), shape);
        p.insert(QStringLiteral("label"), text);
        p.insert(QStringLiteral("x"), rect.x());
        p.insert(QStringLiteral("y"), rect.y());
        p.insert(QStringLiteral("width"), rect.width());
        p.insert(QStringLiteral("height"), rect.height());
        if (shape == QLatin1String("path") && !ours) {
            p.insert(QStringLiteral("points"), pathPoints);
            p.insert(QStringLiteral("closed"), closedPath);
        }
        const QJsonObject data = shapeData(e);
        if (!data.isEmpty())
            p.insert(QStringLiteral("data"), data);
        else
            p.remove(QStringLiteral("data"));
        r.properties = p;
        const int index = int(m_nodes.size());
        m_nodes.append(r);
        NodeOut no;
        no.recordIndex = index;
        no.rect = rect;
        no.ntsmParent = e.user(QStringLiteral("NtsmParent"));
        no.container = container;
        m_nodeInfo.append(no);
        const QString uuid = e.user(QStringLiteral("NtsmId"));
        if (!uuid.isEmpty())
            m_uuidToNode.insert(uuid, index);
        m_sheetToNode.insert(s.id, index);
        // Sub-shapes (e.g. a device icon's parts) are part of this node.
        for (const VShape& sub : s.subs)
            convert(sub, toPage, masterHere, index);
    }

    // First non-empty text of the sub-shapes (depth first), master text included.
    QString subText(const VShape& s, int inheritedMaster) const
    {
        for (const VShape& sub : s.subs) {
            const Eff e(&sub, baseOf(sub, inheritedMaster));
            const QString t = e.text().trimmed();
            if (!t.isEmpty())
                return t;
            const QString deeper = subText(sub, sub.master >= 0 ? sub.master : inheritedMaster);
            if (!deeper.isEmpty())
                return deeper;
        }
        return {};
    }

    // Axis-aligned rectangle covering the whole box?
    static bool isBoxLike(const QPolygonF& pageIn, const QTransform& toPage, qreal w, qreal h)
    {
        if (pageIn.size() != 4)
            return false;
        const QRectF box = toPage.mapRect(QRectF(0, 0, w, h));
        const QRectF poly = pageIn.boundingRect();
        if (std::abs(box.width() - poly.width()) > 1e-3 || std::abs(box.height() - poly.height()) > 1e-3)
            return false;
        for (const QPointF& p : pageIn)
            if (!(qFuzzyCompare(p.x() + 1, poly.left() + 1) || qFuzzyCompare(p.x() + 1, poly.right() + 1)) ||
                !(qFuzzyCompare(p.y() + 1, poly.top() + 1) || qFuzzyCompare(p.y() + 1, poly.bottom() + 1)))
                return false;
        return true;
    }

    QJsonObject lineStyle(const Eff& e, bool connector) const
    {
        QJsonObject p;
        const QColor line = visioColor(e.cell(QStringLiteral("LineColor")));
        const QString pattern = e.cell(QStringLiteral("LinePattern"), QStringLiteral("1"));
        if (pattern == QLatin1String("0"))
            p.insert(QStringLiteral("line_color"), QStringLiteral("transparent"));
        else if (line.isValid())
            p.insert(QStringLiteral("line_color"), line.name());
        if (pattern == QLatin1String("2"))
            p.insert(QStringLiteral("line_pattern"), QStringLiteral("dash"));
        else if (pattern == QLatin1String("3"))
            p.insert(QStringLiteral("line_pattern"), QStringLiteral("dot"));
        else if (pattern == QLatin1String("4"))
            p.insert(QStringLiteral("line_pattern"), QStringLiteral("dashdot"));
        if (e.has(QStringLiteral("LineWeight")))
            p.insert(QStringLiteral("line_width"), std::clamp(e.num(QStringLiteral("LineWeight")) * kPx, 0.5, 12.0));
        if (connector) {
            auto arrow = [](const QString& v) {
                if (v.isEmpty() || v == QLatin1String("0"))
                    return QStringLiteral("none");
                if (v == QLatin1String("1"))
                    return QStringLiteral("open");
                if (v == QLatin1String("22"))
                    return QStringLiteral("diamond");
                if (v == QLatin1String("10"))
                    return QStringLiteral("circle");
                return QStringLiteral("arrow");
            };
            p.insert(QStringLiteral("begin_arrow"), arrow(e.cell(QStringLiteral("BeginArrow"))));
            p.insert(QStringLiteral("end_arrow"), arrow(e.cell(QStringLiteral("EndArrow"))));
            return p;
        }
        const QColor fill = visioColor(e.cell(QStringLiteral("FillForegnd")));
        if (e.cell(QStringLiteral("FillPattern"), QStringLiteral("1")) == QLatin1String("0"))
            p.insert(QStringLiteral("fill"), QStringLiteral("transparent"));
        else if (fill.isValid())
            p.insert(QStringLiteral("fill"), fill.name());
        const QColor tc = visioColor(e.charCell(QStringLiteral("Color")));
        if (tc.isValid())
            p.insert(QStringLiteral("text_color"), tc.name());
        bool ok = false;
        const qreal size = e.charCell(QStringLiteral("Size")).toDouble(&ok);
        if (ok && size > 0)
            p.insert(QStringLiteral("font_size"), std::clamp(size * 72.0, 4.0, 144.0));
        const int style = e.charCell(QStringLiteral("Style")).toInt();
        if (style & 1)
            p.insert(QStringLiteral("bold"), true);
        if (style & 2)
            p.insert(QStringLiteral("italic"), true);
        if (style & 4)
            p.insert(QStringLiteral("underline"), true);
        const QString font = e.charCell(QStringLiteral("Font"));
        bool numeric = false;
        font.toInt(&numeric);
        if (!font.isEmpty() && !numeric && font != QLatin1String("Themed"))
            p.insert(QStringLiteral("font_family"), font);
        return p;
    }

    static QJsonObject shapeData(const Eff& e)
    {
        QJsonObject data;
        for (const VRow& r : e.rows(QStringLiteral("Property"))) {
            QString key = r.cells.value(QStringLiteral("Label")).trimmed();
            if (key.isEmpty())
                key = r.name;
            if (key.isEmpty() || key.size() > 64)
                continue;
            const QString v = r.cells.value(QStringLiteral("Value"));
            const int type = r.cells.value(QStringLiteral("Type")).toInt();
            bool ok = false;
            const double d = v.toDouble(&ok);
            if ((type == 2 || type == 6 || type == 7) && ok)
                data.insert(key, d);
            else if (type == 3)
                data.insert(key, v.compare(QLatin1String("TRUE"), Qt::CaseInsensitive) == 0 || v == QLatin1String("1"));
            else
                data.insert(key, v.left(2048));
        }
        return data;
    }

    void addEdge(const Pending& p, int s, int t)
    {
        ObjectRecord e;
        e.id = newObjectId();
        e.objectType = kTypeEdge;
        e.endpoints.sourceNodeId = m_nodes[s].id;
        e.endpoints.targetNodeId = m_nodes[t].id;
        static const QStringList ports{QStringLiteral("NORTH"), QStringLiteral("SOUTH"), QStringLiteral("EAST"),
                                       QStringLiteral("WEST")};
        QString sp = p.srcPort, tp = p.dstPort;
        if (!ports.contains(sp) || !ports.contains(tp))
            choosePorts(m_nodeInfo[s].rect, m_nodeInfo[t].rect, &sp, &tp);
        e.endpoints.sourcePort = sp;
        e.endpoints.targetPort = tp;
        QJsonObject props = p.props;
        props.insert(QStringLiteral("waypoints"), QJsonArray());
        if (!props.contains(QStringLiteral("style")))
            props.insert(QStringLiteral("style"), QStringLiteral("orthogonal"));
        if (!p.label.isEmpty())
            props.insert(QStringLiteral("label"), p.label);
        e.properties = props;
        m_edges.append(e);
    }

    void addLine(const Pending& p)
    {
        if (p.points.size() < 2)
            return;
        QRectF rect = p.points.boundingRect();
        if (rect.width() < 2)
            rect.adjust(-1, 0, 1, 0);
        if (rect.height() < 2)
            rect.adjust(0, -1, 0, 1);
        QJsonArray pts;
        for (const QPointF& q : p.points)
            pts.append(QJsonArray{(q.x() - rect.x()) / rect.width(), (q.y() - rect.y()) / rect.height()});
        ObjectRecord r;
        r.id = newObjectId();
        r.objectType = kTypeNode;
        QJsonObject props{{QStringLiteral("shape"), QStringLiteral("path")},
                          {QStringLiteral("label"), p.label},
                          {QStringLiteral("x"), rect.x()},
                          {QStringLiteral("y"), rect.y()},
                          {QStringLiteral("width"), rect.width()},
                          {QStringLiteral("height"), rect.height()},
                          {QStringLiteral("points"), pts},
                          {QStringLiteral("closed"), false},
                          {QStringLiteral("fill"), QStringLiteral("transparent")}};
        for (const char* k : {"line_color", "line_width", "line_pattern"})
            if (p.props.contains(QLatin1String(k)))
                props.insert(QLatin1String(k), p.props.value(QLatin1String(k)));
        r.properties = props;
        m_nodes.append(r);
        NodeOut no;
        no.recordIndex = int(m_nodes.size()) - 1;
        no.rect = rect;
        m_nodeInfo.append(no);
    }

    // Parents (our NtsmParent, else geometric containment in a container) and
    // container-relative coordinates.
    void finish()
    {
        const int n = int(m_nodes.size());
        QVector<int> parent(n, -1);
        for (int i = 0; i < n; ++i) {
            const NodeOut& ni = m_nodeInfo[i];
            if (!ni.ntsmParent.isEmpty() && m_uuidToNode.contains(ni.ntsmParent)) {
                const int pi = m_uuidToNode.value(ni.ntsmParent);
                if (pi != i && m_nodeInfo[pi].container)
                    parent[i] = pi;
                continue;
            }
            if (!ni.ntsmParent.isEmpty())
                continue;
            qreal bestArea = 1e300;
            for (int j = 0; j < n; ++j) {
                if (j == i || !m_nodeInfo[j].container || !m_nodeInfo[j].rect.contains(ni.rect))
                    continue;
                if (ni.container && m_nodeInfo[j].rect == ni.rect)
                    continue;
                const qreal area = m_nodeInfo[j].rect.width() * m_nodeInfo[j].rect.height();
                if (area < bestArea) {
                    bestArea = area;
                    parent[i] = j;
                }
            }
        }
        // Break cycles defensively.
        for (int i = 0; i < n; ++i) {
            int p = parent[i];
            for (int guard = 0; p >= 0 && guard <= n; ++guard) {
                if (p == i) {
                    parent[i] = -1;
                    break;
                }
                p = parent[p];
            }
        }
        for (int i = 0; i < n; ++i) {
            if (parent[i] < 0)
                continue;
            ObjectRecord& r = m_nodes[i];
            r.parentId = m_nodes[parent[i]].id;
            const QRectF pr = m_nodeInfo[parent[i]].rect;
            r.properties.insert(QStringLiteral("x"), m_nodeInfo[i].rect.x() - pr.x());
            r.properties.insert(QStringLiteral("y"), m_nodeInfo[i].rect.y() - pr.y());
        }
        if (m_foreign)
            m_out->warnings.append(QStringLiteral("%1 picture/embedded object(s) were skipped").arg(m_foreign));
        m_out->records = orderForCreate(m_nodes + m_edges);
    }

    const ZipReader& m_zip;
    ImportedDiagram* m_out;
    QHash<int, VMaster> m_masters;
    qreal m_pageTop = 0;
    qreal m_pageHeightIn = 11;
    QVector<ObjectRecord> m_nodes, m_edges;
    QVector<NodeOut> m_nodeInfo;
    QHash<int, int> m_sheetToNode;
    QHash<QString, int> m_uuidToNode;
    QVector<Pending> m_pendingConnectors;
    int m_foreign = 0;
};

} // namespace

bool readVisioDrawing(const QString& path, ImportedDiagram* out, QString* error)
{
    ZipReader zip(path);
    if (!zip.isOpen()) {
        if (error)
            *error = QStringLiteral("not a Visio 2013+ package (cannot open it as a ZIP archive); old binary .vsd "
                                    "files must be saved as .vsdx in Visio first");
        return false;
    }
    return DrawingReader(zip, out).read(error);
}

bool readVisioStencil(const QString& path, StencilCategory* out, QStringList* warnings, QString* error)
{
    ZipReader zip(path);
    if (!zip.isOpen()) {
        if (error)
            *error = QStringLiteral("not a Visio 2013+ stencil (cannot open it as a ZIP archive)");
        return false;
    }
    const auto pkg = readRels(zip, QString());
    const QString doc = relTarget(pkg, QStringLiteral("/document"));
    const auto docRels = readRels(zip, doc);
    const QString mastersPart = relTarget(docRels, QStringLiteral("/masters"));
    if (doc.isEmpty() || mastersPart.isEmpty()) {
        if (error)
            *error = QStringLiteral("the file has no masters (shapes)");
        return false;
    }
    const auto rels = readRels(zip, mastersPart);
    out->name = QFileInfo(path).completeBaseName().left(128);
    out->items.clear();
    QXmlStreamReader x(zip.read(mastersPart));
    int order = 0, skipped = 0;
    while (!x.atEnd()) {
        x.readNext();
        if (!x.isStartElement() || x.name() != QLatin1String("Master"))
            continue;
        if (x.attributes().value(QLatin1String("Hidden")) == QLatin1String("1")) {
            x.skipCurrentElement();
            continue;
        }
        QString name = x.attributes().value(QLatin1String("Name")).toString();
        if (name.isEmpty())
            name = x.attributes().value(QLatin1String("NameU")).toString();
        QString target;
        while (x.readNextStartElement()) {
            if (x.name() == QLatin1String("Rel"))
                target = rels.value(x.attributes().value(kNsR, QLatin1String("id")).toString()).second;
            x.skipCurrentElement();
        }
        if (out->items.size() >= 500) {
            ++skipped;
            continue;
        }
        const QVector<VShape> shapes = readShapesPart(zip.read(target), nullptr);
        if (shapes.isEmpty())
            continue;
        const VShape& top = shapes.first();
        const Eff e(&top, nullptr);
        StencilItem item;
        item.id = newObjectId();
        item.name = (name.isEmpty() ? QStringLiteral("Shape") : name).left(128);
        QString shape = e.user(QStringLiteral("NtsmShape"));
        if (shape.isEmpty())
            shape = basicFromName(name);
        if (shape.isEmpty())
            shape = guessShape(name);
        static const QRegularExpression valid(QStringLiteral("^[A-Za-z0-9_\\-]{1,32}$"));
        item.shape = valid.match(shape).hasMatch() ? shape : QStringLiteral("rectangle");
        item.width = std::clamp(e.num(QStringLiteral("Width"), 1.25) * kPx, 10.0, 2000.0);
        item.height = std::clamp(e.num(QStringLiteral("Height"), 0.8) * kPx, 10.0, 2000.0);
        // Shape Data -> item properties (flat values only).
        for (const VRow& r : e.rows(QStringLiteral("Property"))) {
            QString key = r.cells.value(QStringLiteral("Label")).trimmed();
            if (key.isEmpty())
                key = r.name;
            if (key.isEmpty() || key.size() > 64 || item.properties.size() >= 200)
                continue;
            const QString v = r.cells.value(QStringLiteral("Value"));
            const int type = r.cells.value(QStringLiteral("Type")).toInt();
            bool ok = false;
            const double d = v.toDouble(&ok);
            if (type == 2 && ok)
                item.properties.insert(key, d);
            else if (type == 3)
                item.properties.insert(key, v.compare(QLatin1String("TRUE"), Qt::CaseInsensitive) == 0 ||
                                                v == QLatin1String("1"));
            else
                item.properties.insert(key, v.left(2048));
        }
        // Colours (flat style keys).
        const QJsonObject own = QJsonDocument::fromJson(e.user(QStringLiteral("NtsmJson")).toUtf8()).object();
        for (const char* k : {"fill", "line_color", "text_color", "line_width", "font_size"}) {
            const QJsonValue v = own.value(QLatin1String(k));
            if (v.isString() || v.isDouble())
                item.style.insert(QLatin1String(k), v);
        }
        if (own.isEmpty()) {
            const QColor fill = visioColor(e.cell(QStringLiteral("FillForegnd")));
            if (fill.isValid() && e.cell(QStringLiteral("FillPattern"), QStringLiteral("1")) != QLatin1String("0"))
                item.style.insert(QStringLiteral("fill"), fill.name());
            const QColor line = visioColor(e.cell(QStringLiteral("LineColor")));
            if (line.isValid())
                item.style.insert(QStringLiteral("line_color"), line.name());
        }
        item.sortOrder = order++;
        out->items.append(item);
    }
    if (skipped && warnings)
        warnings->append(QStringLiteral("%1 more masters were skipped (a category holds at most 500 shapes)").arg(skipped));
    if (out->items.isEmpty()) {
        if (error)
            *error = QStringLiteral("the stencil contains no shapes");
        return false;
    }
    return true;
}

} // namespace visio::io
