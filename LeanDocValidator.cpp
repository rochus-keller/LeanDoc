/*
* Copyright 2026 Rochus Keller <mailto:me@rochus-keller.ch>
*
* This file is part of the LeanDoc document language project.
*
* The following is the license that applies to this copy of the
* file. For a license to use the file under conditions
* other than those described here, please email to me@rochus-keller.ch.
*
* GNU General Public License Usage
* This file may be used under the terms of the GNU General Public
* License (GPL) versions 2.0 or 3.0 as published by the Free Software
* Foundation and appearing in the file LICENSE.GPL included in
* the packaging of this file. Please review the following information
* to ensure GNU General Public Licensing requirements will be met:
* http://www.fsf.org/licensing/licenses/info/GPLv2.html and
* http://www.gnu.org/copyleft/gpl.html.
*/

#include "LeanDocValidator.h"
using namespace LeanDoc;

static bool isValidIdentifier(const QString& s)
{
    if( s.isEmpty() )
        return false;
    if( !s[0].isLetter() && s[0] != '_')
        return false;
    for( int i = 1; i < s.size(); ++i) {
        const QChar c = s[i];
        if( !c.isLetterOrNumber() && c != '_' && c != '-' )
            return false;
    }
    return true;
}

static int parseColsCount(const QString& raw)
{
    QString v = raw.trimmed();
    if( v.startsWith('"') && v.endsWith('"'))
        v = v.mid(1, v.size()-2);
    if( v.isEmpty())
        return 0;
    const QStringList specs = v.split(',');
    bool ok = false;
    const int n = specs.first().trimmed().toInt(&ok);
    if( specs.size() == 1 && ok )
        return n;
    int count = 0;
    foreach( const QString& spec, specs ) {
        const int star = spec.indexOf('*');
        const int rep = star > 0 ? spec.left(star).trimmed().toInt(&ok) : 0;
        count += star > 0 && ok ? rep : 1;
    }
    return count;
}

void Validator::validate(const Node* doc)
{
    diagnostics.clear();
    danchors.clear();
    danchorLines.clear();
    dautoAnchors.clear();
    dambiguousAutoAnchors.clear();
    dstrayTitle = 0;

    if( !doc || doc->kind != Node::K_Document)
        return;

    if( !doc->kv.contains("title")) {
        for( int i = 0; i < doc->children.size(); ++i) {
            const Node* child = doc->children[i];
            if( child && child->kind == Node::K_Section) {
                if( child->level == 1)
                    dstrayTitle = child;
                break;
            }
        }
    }

    collectAnchors(doc);
    collectAutoAnchors(doc);

    checkDocAttrs(doc);

    // check attributes, references, context, etc.
    checkNode(doc);
}

void Validator::collectAnchors(const Node* n)
{
    if( !n )
        return;

    // explicit block anchor from metadata
    if( n->meta && !n->meta->anchorId.isEmpty()) {
        const QString& id = n->meta->anchorId;
        const int line = n->meta->pos.row;
        const quint16 file = n->file;

        if( !isValidIdentifier(id))
            error(file, line, "invalid anchor ID '[[" + id +
                  "]]'; must match IDENTIFIER (start with letter/underscore, "
                  "then letters/digits/underscore/hyphen)");

        if( danchors.contains(id))
            error(file, line, "duplicate anchor ID '[[" + id +
                  "]]' (first declared at line " +
                  QString::number(danchorLines.value(id)) + ")");
        else {
            danchors.insert(id);
            danchorLines.insert(id, line);
        }
    }

    if( (n->kind == Node::K_AnchorInline || n->kind == Node::K_BiblioAnchor) &&
            !n->name.isEmpty()) {
        const QString& id = n->name;
        const int line = n->pos.row;
        const quint16 file = n->file;

        if( !isValidIdentifier(id))
            error(file, line, "invalid inline anchor ID '" + id +
                  "'; must match IDENTIFIER");

        if( danchors.contains(id))
            error(file, line, "duplicate anchor ID '" + id +
                  "' (first declared at line " +
                  QString::number(danchorLines.value(id)) + ")");
        else {
            danchors.insert(id);
            danchorLines.insert(id, line);
        }
    }

    for( int i = 0; i < n->children.size(); ++i)
        collectAnchors(n->children[i]);
}

void Validator::collectAutoAnchors(const Node* n)
{
    if( !n )
        return;

    // section titles automatically become anchors
    if( n->kind == Node::K_Section &&
            (!n->meta || n->meta->anchorId.isEmpty())) {
        const QString id = derivedSectionId(n->name);
        if( !id.isEmpty()) { // an explicit [[id]] anchor replaces the derived one
            if( danchors.contains(id) || dautoAnchors.contains(id))
                dambiguousAutoAnchors.insert(id);
            else
                dautoAnchors.insert(id);
        }
    }

    for( int i = 0; i < n->children.size(); ++i)
        collectAutoAnchors(n->children[i]);
}

void Validator::checkNode(const Node* n)
{
    if( !n )
        return;

    switch( n->kind ) {
    case Node::K_Table:
        checkTableAttrs(n);
        checkTableCellCount(n);
        break;
    case Node::K_Xref:
        checkXref(n);
        break;
    case Node::K_DelimitedBlock:
        checkBlockAttrs(n);
        checkRoleContext(n);
        checkSourceAttrContext(n);
        checkAdmonitionAttrContext(n);
        break;
    case Node::K_List:
        checkBlockAttrs(n);
        checkRoleContext(n);
        checkColsOnNonTable(n);
        break;
    case Node::K_Paragraph:
        checkBlockAttrs(n);
        checkRoleContext(n);
        checkColsOnNonTable(n);
        break;
    case Node::K_Section:
        if( n->level == 1) {
            QString msg = "level-0 heading '= " + n->name +
                          "' outside the document header; only the document title may use a single '='";
            if( n == dstrayTitle)
                msg += " (content before it prevents header recognition)";
            error(n->file, n->pos.row, msg);
        }
        checkBlockAttrs(n);
        checkRoleContext(n);
        checkColsOnNonTable(n);
        break;
    case Node::K_AdmonitionParagraph:
        checkBlockAttrs(n);
        checkRoleContext(n);
        checkColsOnNonTable(n);
        break;
    case Node::K_BlockMacro:
        checkBlockAttrs(n);
        checkRoleContext(n);
        break;
    default:
        break;
    }

    for( int i = 0; i < n->children.size(); ++i )
        checkNode(n->children[i]);
    for( int i = 0; i < n->titleChildren.size(); ++i )
        checkNode(n->titleChildren[i]);
}

static bool isValidColSpec(const QString& raw)
{
    const QString s = raw.trimmed();
    QString inner = s;
    if( inner.startsWith('"') && inner.endsWith('"'))
        inner = inner.mid(1, inner.size()-2);
    if( inner.isEmpty())
        return false;

    const QStringList parts = inner.split(',');
    for( int i = 0; i < parts.size(); ++i) {
        QString p = parts[i].trimmed();
        const int star = p.indexOf('*');
        if( star > 0 ) {
            bool ok = false;
            p.left(star).toInt(&ok);
            if( !ok )
                return false;
            p = p.mid(star+1);
            if( p.isEmpty() )
                continue; // N* alone
        }
        if( p.isEmpty() )
            return false; // empty entry (trailing/double comma)

        if( p.contains('%') )
            return false;

        bool hasDigit = false;
        bool hasAlign = false;
        for( int j = 0; j < p.size(); ++j) {
            const QChar c = p[j];
            if( c.isDigit()) {
                if( hasAlign )
                    return false;
                hasDigit = true;
            } else if( c == '<' || c == '^' || c == '>') {
                hasAlign = true;
            } else {
                return false;
            }
        }
        if( !hasDigit && !hasAlign )
            return false;
    }
    return true;
}

// known table options per spec
static bool isKnownTableOption(const QString& opt)
{
    return opt == "header" || opt == "footer" || opt == "autowidth";
}

void Validator::checkTableAttrs(const Node* n)
{
    if( !n->meta )
        return;

    const QMap<QString, QString>& a = n->meta->attrs;
    for( QMap<QString, QString>::ConstIterator it = a.constBegin(); it != a.constEnd(); ++it) {
        const QString& key = it.key();

        if( key == "width") {
            error(n->file, n->pos.row, "unsupported table attribute 'width'; "
                  "table width is determined by the rendering backend");
        } else if( key == "cols") {
            if( !isValidColSpec(it.value()))
                error(n->file, n->pos.row, "invalid 'cols' format '" + it.value() +
                      "'; expected relative widths (e.g. \"1,2,3\") "
                      "or alignment (e.g. \"<,^,>\")");
        } else if( key == "options") {
            const QString v = it.value().trimmed();
            QString inner = v;
            if( inner.startsWith('"') && inner.endsWith('"'))
                inner = inner.mid(1, inner.size()-2);
            const QStringList opts = inner.split(',');
            for( int i = 0; i < opts.size(); ++i) {
                const QString opt = opts[i].trimmed();
                if( !opt.isEmpty() && !isKnownTableOption(opt))
                    error(n->file, n->pos.row, "unknown table option '" + opt + "'");
            }
        } else if( key.startsWith("positional")) {
            // positional args: first is typically a block role; ignore for tables
        } else if( key == "id" || key == "role") {
            // valid general attributes
        } else {
            error(n->file, n->pos.row, "unknown table attribute '" + key + "'");
        }
    }
}

void Validator::checkTableCellCount(const Node* n)
{
    if( !n->meta || !n->meta->attrs.contains("cols"))
        return;

    // cross-check cols count vs actual table cell count
    const int specCols = parseColsCount(n->meta->attrs.value("cols"));
    if( specCols <= 0)
        return;

    // count total cells and check each row
    for( int i = 0; i < n->children.size(); ++i) {
        const Node* row = n->children[i];
        if( !row || row->kind != Node::K_TableRow)
            continue;
        const int rowCols = row->children.size();
        if( rowCols != specCols)
            error(n->file, row->pos.row, "table row has " + QString::number(rowCols) +
                  " cells but cols attribute specifies " +
                  QString::number(specCols) + " columns");
    }
}

void Validator::checkBlockAttrs(const Node* n)
{
    if( !n->meta )
        return;

    const QMap<QString, QString>& a = n->meta->attrs;
    for( QMap<QString, QString>::ConstIterator it = a.constBegin(); it != a.constEnd(); ++it) {
        const QString& key = it.key();

        if( key.startsWith("positional") )
            continue;

        // known valid general attributes
        if( key == "id" || key == "role" || key == "options" || key == "reftext")
            continue;

        // known valid named attributes for delimited/code blocks
        if( n->kind == Node::K_DelimitedBlock &&
            (key == "source" || key == "language" || key == "linenums"))
            continue;

        if( key == "cols") {
            error(n->file, n->pos.row, "'cols' attribute is only valid on table blocks");
            continue;
        }

        // presentation-only attributes not supported in LeanDoc
        if( key == "width" || key == "height") {
            error(n->file, n->pos.row, "unsupported presentation attribute '" + key + "'");
            continue;
        }

        warn(n->file, n->pos.row, "unknown attribute '" + key + "' on " +
             QString(n->nodeKindName()) + " block");
    }
}

void Validator::checkSourceAttrContext(const Node* n)
{
    if( !n->meta)
        return;

    // [source,lang] should only appear before listing (----) or open (--) blocks
    const QMap<QString, QString>& a = n->meta->attrs;
    bool hasSource = false;
    for( QMap<QString, QString>::ConstIterator it = a.constBegin(); it != a.constEnd(); ++it) {
        if( it.key().startsWith("positional") && it.value() == "source") {
            hasSource = true;
            break;
        }
        if( it.key() == "source") {
            hasSource = true;
            break;
        }
    }
    if( !hasSource)
        return;

    if( n->kind != Node::K_DelimitedBlock)
        return;

    // only listing (----) and open (--) blocks are valid targets
    if( n->delimKind != Node::DK_Listing && n->delimKind != Node::DK_Open)
        error(n->file, n->pos.row, "[source] attribute is only valid on listing (----) "
              "or open (--) blocks");
}

void Validator::checkAdmonitionAttrContext(const Node* n)
{
    if( !n->meta)
        return;

    // admonition-type attributes ([NOTE], [TIP], etc.) before non-delimited blocks
    const QMap<QString, QString>& a = n->meta->attrs;
    static const char* admonTypes[] = {"NOTE", "TIP", "WARNING", "CAUTION", "IMPORTANT"};
    const int nadmon = 5;

    for( QMap<QString, QString>::ConstIterator it = a.constBegin(); it != a.constEnd(); ++it) {
        if( !it.key().startsWith("positional"))
            continue;
        const QString v = it.value();
        for( int i = 0; i < nadmon; ++i) {
            if( v == admonTypes[i]) {
                // admonition as block attribute is valid only on open (--) or example (====) blocks
                if( n->kind != Node::K_DelimitedBlock ||
                    (n->delimKind != Node::DK_Open && n->delimKind != Node::DK_Example))
                    error(n->file, n->pos.row, "[" + v + "] attribute is only valid on "
                          "open (--) or example (====) delimited blocks");
                break;
            }
        }
    }
}

static bool isSectionRole(const QString& role)
{
    // the closed vocabulary of section roles per spec
    return role == "part" || role == "bibliography" || role == "appendix" ||
           role == "glossary" || role == "index" || role == "abstract" ||
           role == "preface" || role == "dedication" || role == "colophon" ||
           role == "discrete";
}

static bool isKnownBlockStyle(const QString& s)
{
    // block styles valid as the first positional attribute of non-section blocks
    return s == "source" || s == "quote" || s == "verse" || s == "listing" ||
           s == "literal" || s == "example" || s == "sidebar" ||
           s == "NOTE" || s == "TIP" || s == "WARNING" ||
           s == "CAUTION" || s == "IMPORTANT";
}

void Validator::checkRoleContext(const Node* n)
{
    if( !n->meta)
        return;

    const QMap<QString, QString>& a = n->meta->attrs;
    for( QMap<QString, QString>::ConstIterator it = a.constBegin(); it != a.constEnd(); ++it) {
        const bool isStyle = it.key() == "positional0";
        const bool isRoleAttr = it.key() == "role";
        if( !isStyle && !isRoleAttr)
            continue;

        QString role = it.value();
        if( role.startsWith('"') && role.endsWith('"'))
            role = role.mid(1, role.size()-2);
        if( role.startsWith('.'))
            role = role.mid(1);

        if( n->kind == Node::K_Section) {
            if( isRoleAttr)
                continue; // [role="..."] custom CSS roles remain open
            if( !isSectionRole(role)) {
                error(n->file, n->pos.row, "unknown section role '" + role +
                      "'; valid roles are part, bibliography, glossary, "
                      "index, abstract, preface, dedication, colophon, appendix, discrete");
                continue;
            }
            if( role == "part" && n->level != 2) // '==' sections carry level 2
                error(n->file, n->pos.row, "[part] is only valid on level-1 (==) sections");
        } else {
            // section roles applied outside a section are errors
            if( isSectionRole(role))
                error(n->file, n->pos.row, "role '" + role + "' is only valid on section blocks");
            else if( isStyle && !isKnownBlockStyle(role) && n->kind != Node::K_Table)
                error(n->file, n->pos.row, "unknown block style '" + role + "'");
        }
    }
}

void Validator::checkDocAttrs(const Node* doc)
{
    const int line = doc->pos.row;
    const quint16 file = doc->file;
    QMap<QString,QString>::ConstIterator it = doc->kv.constBegin();
    for( ; it != doc->kv.constEnd(); ++it) {
        if( !it.key().startsWith("attr:"))
            continue;
        const QString name = it.key().mid(5);
        const QString val = it.value().trimmed();

        if( name == "toc") {
            if( !val.isEmpty() && val != "auto" && val != "preamble" &&
                val != "left" && val != "right")
                error(file, line, "invalid ':toc:' value '" + val +
                      "'; expected auto, preamble, left or right");
        } else if( name == "toclevels") {
            bool ok = false;
            const int lv = val.toInt(&ok);
            if( !ok || lv < 1 || lv > 5)
                error(file, line, "invalid ':toclevels:' value '" + val +
                      "'; expected a number from 1 to 5");
        } else if( name == "xrefstyle") {
            if( val != "short" && val != "full" && val != "basic")
                error(file, line, "invalid ':xrefstyle:' value '" + val +
                      "'; expected short, full or basic");
        } else if( name == "sectnums" || name == "numbered") {
            if( !val.isEmpty())
                error(file, line, "':" + name + ":' takes no value");
        }
        // any other attribute is a user attribute (open vocabulary)
    }
}

void Validator::checkColsOnNonTable(const Node* n)
{
    if( !n->meta)
        return;
    // warn about cols attribute on non-table blocks
    if( n->meta->attrs.contains("cols"))
        error(n->file, n->pos.row, "'cols' attribute is only valid on table blocks");
}

void Validator::checkXref(const Node* n)
{
    if( n->target.isEmpty()) return;

    const QString id = n->target.trimmed();
    if( danchors.contains(id))
        return;
    if( dambiguousAutoAnchors.contains(id)) {
        warn(n->file, n->pos.row, "ambiguous cross-reference '<<" + id +
             ">>': several section titles derive this anchor ID; "
             "add an explicit [[" + id + "]] anchor");
        return;
    }
    if( dautoAnchors.contains(id))
        return;
    warn(n->file, n->pos.row, "unresolved cross-reference '<<" + id + ">>'");
}

void Validator::warn(quint16 file, int line, const QString& msg)
{
    diagnostics.append(Diagnostic(Diagnostic::Warning, file, line, msg));
}

void Validator::error(quint16 file, int line, const QString& msg)
{
    diagnostics.append(Diagnostic(Diagnostic::Error, file, line, msg));
}
