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

#include "LeanDocParser2.h"
#include <QRegExp>
using namespace LeanDoc;

static inline bool FIRST_section(int k) {
    return k == LineTok::T_SECTION;
}

static inline bool FIRST_list(int k) {
    return k == LineTok::T_UL_ITEM || k == LineTok::T_OL_ITEM || k == LineTok::T_DESC_TERM;
}

static inline bool FIRST_delimited(int k) {
    return k == LineTok::T_DELIM_LISTING || k == LineTok::T_DELIM_LITERAL ||
           k == LineTok::T_DELIM_QUOTE   || k == LineTok::T_DELIM_EXAMPLE ||
           k == LineTok::T_DELIM_SIDEBAR  || k == LineTok::T_DELIM_OPEN ||
           k == LineTok::T_DELIM_COMMENT;
}

static inline bool FIRST_blockMeta(int k) {
    return k == LineTok::T_BLOCK_ANCHOR || k == LineTok::T_BLOCK_ATTRS || k == LineTok::T_BLOCK_TITLE;
}

static inline bool terminatesParagraph(int k) {
    return k == LineTok::T_BLANK || FIRST_section(k) || FIRST_list(k) ||
           k == LineTok::T_TABLE_DELIM || FIRST_delimited(k) ||
           k == LineTok::T_ADMONITION || k == LineTok::T_BLOCK_MACRO ||
           k == LineTok::T_DIRECTIVE || FIRST_blockMeta(k) ||
           k == LineTok::T_THEMATIC ||
           k == LineTok::T_LIST_CONT || k == LineTok::T_EOF;
}

// IDENTIFIER = ( ALPHA | "_" ) ( ALPHA | DIGIT | "_" | "-" )* ;
static bool isValidIdentifier(const QString& s)
{
    if( s.isEmpty())
        return false;
    if( !s[0].isLetter() && s[0] != '_')
        return false;
    for( int i = 1; i < s.size(); ++i) {
        const QChar c = s[i];
        if( !c.isLetterOrNumber() && c != '_' && c != '-')
            return false;
    }
    return true;
}

static void splitAnchor(const QString& inner, Node* an)
{
    const int comma = inner.indexOf(',');
    if( comma < 0 )
        an->name = inner.trimmed();
    else {
        an->name = inner.left(comma).trimmed();
        an->text = inner.mid(comma+1).trimmed();
    }
}

static int sectionLevel(const QString& raw) {
    const QString s = raw.trimmed();
    int n = 0;
    while( n < s.size() && s[n] == '=')
        ++n;
    return n;
}

static QString sectionTitle(const QString& raw) {
    const QString s = raw.trimmed();
    int n = 0;
    while( n < s.size() && s[n] == '=')
        ++n;
    return s.mid(n).trimmed();
}

static int markerLevel(const QString& raw, QChar marker) {
    const QString s = raw.trimmed();
    int n = 0;
    while( n < s.size() && s[n] == marker)
        ++n;
    return n;
}

static QString markerText(const QString& raw, QChar marker) {
    const QString s = raw.trimmed();
    int n = 0;
    while( n < s.size() && s[n] == marker)
        ++n;
    return s.mid(n).trimmed();
}

static bool matchAt(const QString& s, int pos, const char* pat, int patLen)
{
    if( pos + patLen > s.size()) return false;
    for( int k = 0; k < patLen; ++k)
        if( s[pos + k] != QLatin1Char(pat[k]))
            return false;
    return true;
}

static bool isEscaped(const QString& s, int pos)
{
    // true if s[pos] is preceded by an odd number of backslashes
    int n = 0;
    while( pos - n - 1 >= 0 && s[pos-n-1] == '\\' )
        ++n;
    return n % 2 == 1;
}

static int findDelim(const QString& s, int start, const char* pat, int patLen)
{
    for( int i = start; i <= s.size() - patLen; ++i)
        if( matchAt(s, i, pat, patLen) && !isEscaped(s, i) )
            return i;
    return -1;
}

struct InlineDelim {
    const char* open;
    int openLen;
    const char* close;
    int closeLen;
    Node::Kind kind;
    bool recurse;
    bool constrained;
};

static const InlineDelim inlineDelims[] = {
    { "**", 2, "**", 2, Node::K_Bold, true, false },
    { "__", 2, "__", 2, Node::K_Italic, true, false },
    { "``", 2, "``", 2, Node::K_Monospace, true, false },
    { "##", 2, "##", 2, Node::K_Highlight, true, false },
    { "*",  1, "*",  1, Node::K_Bold, true, true },
    { "_",  1, "_",  1, Node::K_Italic, true, true },
    { "`",  1, "`",  1, Node::K_Monospace, false, true },
    { "#",  1, "#",  1, Node::K_Highlight, true, true },
    { "^",  1, "^",  1, Node::K_Superscript, false, false },
    { "~",  1, "~",  1, Node::K_Subscript, false, false }
};

static inline bool isWordChar(QChar c)
{
    return c.isLetterOrNumber() || c == '_';
}

// constrained delimiter at s[open]: preceded by start or a non-word character,
// content starts and ends with non-space, closing delimiter not followed by a word character
static int findConstrainedClose(const QString& s, int open, char d)
{
    if( open > 0 && isWordChar(s[open-1]))
        return -1;
    if( open + 1 >= s.size() || s[open+1].isSpace())
        return -1;
    for( int j = open + 2; j < s.size(); ++j)
    {
        if( s[j] != QLatin1Char(d))
            continue;
        if( s[j-1].isSpace() || (d != '`' && isEscaped(s, j)) )
            continue;
        if( j + 1 < s.size() && isWordChar(s[j+1]))
            continue;
        return j;
    }
    return -1;
}

// smart quote "`text`" or '`text`' at s[open]; returns the index of the closing backtick, or -1
static int findSmartQuoteClose(const QString& s, int open)
{
    const QChar q = s[open];
    if( open > 0 && isWordChar(s[open-1]))
        return -1;
    if( open + 2 >= s.size() || s[open+2].isSpace())
        return -1;
    for( int j = open + 3; j + 1 < s.size(); ++j)
    {
        if( s[j] != '`' || s[j+1] != q )
            continue;
        if( s[j-1].isSpace() || isEscaped(s, j) )
            continue;
        if( j + 2 < s.size() && isWordChar(s[j+2]))
            continue;
        return j;
    }
    return -1;
}

static inline bool isEscapable(QChar c)
{
    static const QString set = "*_`^~#[]{}<>\\+.:|()";
    return set.contains(c);
}
static const int inlineDelimCount = (int)(sizeof(inlineDelims) / sizeof(inlineDelims[0]));

static int matchInlineDelim(const QString& s, int i, int* close)
{
    for( int d = 0; d < inlineDelimCount; ++d) {
        const InlineDelim& dl = inlineDelims[d];
        if( !matchAt(s, i, dl.open, dl.openLen))
            continue;
        const int j = dl.openLen == 1 && dl.constrained
                ? findConstrainedClose(s, i, dl.open[0])
                : findDelim(s, i + dl.openLen, dl.close, dl.closeLen);
        if( j > i + dl.openLen) {
            if( dl.kind == Node::K_Superscript || dl.kind == Node::K_Subscript ) {
                bool hasSpace = false;
                for( int k = i + dl.openLen; k < j; ++k ) {
                    if( s[k].isSpace() ) { hasSpace = true; break; }
                }
                if( hasSpace )
                    continue;
            }
            *close = j;
            return d;
        }
    }
    return -1;
}

// length of a role prefix [.name] at s[i], or 0
static int rolePrefixLen(const QString& s, int i)
{
    if( !matchAt(s, i, "[.", 2))
        return 0;
    int j = i + 2;
    while( j < s.size() && (s[j].isLetterOrNumber() || s[j] == '-' || s[j] == '_'))
        ++j;
    if( j == i + 2 || j >= s.size() || s[j] != ']')
        return 0;
    return j + 1 - i;
}

static inline bool isEmailLocalChar(QChar c)
{
    return c.isLetterOrNumber() || c == '.' || c == '_' || c == '%' || c == '+' || c == '-';
}

static inline bool isEmailDomainChar(QChar c)
{
    return c.isLetterOrNumber() || c == '-';
}

// length of a bare email address starting at s[i], or 0
static int emailLen(const QString& s, int i)
{
    if( !s[i].isLetterOrNumber() || (i > 0 && isEmailLocalChar(s[i-1])) )
        return 0;
    int j = i;
    while( j < s.size() && isEmailLocalChar(s[j]) )
        ++j;
    if( j >= s.size() || s[j] != '@' )
        return 0;
    ++j;
    int labels = 0;
    int end = 0;
    while( j < s.size() && isEmailDomainChar(s[j]) ) {
        while( j < s.size() && isEmailDomainChar(s[j]) )
            ++j;
        ++labels;
        end = j;
        if( j + 1 < s.size() && s[j] == '.' && isEmailDomainChar(s[j+1]) )
            ++j;
        else
            break;
    }
    return labels >= 2 ? end - i : 0;
}

static bool isUrlSchemeStart(const QString& s, int i)
{
    return s.mid(i).startsWith("http://") || s.mid(i).startsWith("https://") ||
           s.mid(i).startsWith("ftp://")  || s.mid(i).startsWith("irc://") ||
           s.mid(i).startsWith("mailto:");
}

static bool isInlineMacroName(const QString& name)
{
    // kbd, btn, menu, pass unsupported
    return name == "image" || name == "link" || name == "mailto" || name == "xref" ||
           name == "footnote" || name == "latexmath" || name == "anchor";
}

static quint8 tokKindToDelimKind(LineTok::Kind k)
{
    switch( k ) {
    case LineTok::T_DELIM_LISTING:
        return Node::DK_Listing;
    case LineTok::T_DELIM_LITERAL:
        return Node::DK_Literal;
    case LineTok::T_DELIM_QUOTE:
        return Node::DK_Quote;
    case LineTok::T_DELIM_EXAMPLE:
        return Node::DK_Example;
    case LineTok::T_DELIM_SIDEBAR:
        return Node::DK_Sidebar;
    case LineTok::T_DELIM_OPEN:
        return Node::DK_Open;
    case LineTok::T_DELIM_COMMENT:
        return Node::DK_Comment;
    default:
        return Node::DK_None;
    }
}

// split a table row on unescaped '|', honouring \|
static QStringList splitUnescapedPipe(const QString& s)
{
    QStringList out;
    QString acc;
    for( int i = 0; i < s.size(); ++i ) {
        if( s[i] == '\\' && i + 1 < s.size() && s[i+1] == '|') {
            acc.append('|');
            ++i;
        } else if( s[i] == '|') {
            out.append(acc.trimmed());
            acc.clear();
        } else {
            acc.append(s[i]);
        }
    }
    out.append(acc.trimmed());
    return out;
}

bool Parser::accept(LineTok::Kind k)
{
    if( la(0).kind == k) {
        take();
        return true;
    }
    return false;
}

bool Parser::expect(LineTok::Kind k, const char* where)
{
    if( la(0).kind == k) {
        take();
        return true;
    }
    errors << Error(QString("expected %1 in %2").arg(LineTok::kindName(k)).arg(where), file, la(0).lineNo, 1);
    return false;
}

void Parser::error(const QString& msg, int row, int col)
{
    errors << Error(msg, file, row, col);
}

void Parser::skipBlankLines()
{
    while( la(0).kind == LineTok::T_BLANK )
        take();
}

QString Parser::stripOuter(const QString& s, QChar a, QChar b)
{
    if( s.size() >= 2 && s[0] == a && s[s.size()-1] == b )
        return s.mid(1, s.size()-2);
    return s;
}

// split on commas but respect quoted strings
static QStringList splitAttrComma(const QString& s)
{
    QStringList out;
    QString acc;
    bool inQuote = false;
    QChar quoteChar;
    for( int i = 0; i < s.size(); ++i ) {
        const QChar c = s[i];
        if( !inQuote && (c == '"' || c == '\'') ) {
            inQuote = true;
            quoteChar = c;
            acc.append(c);
        } else if( inQuote && c == quoteChar ) {
            inQuote = false;
            acc.append(c);
        } else if( !inQuote && c == ',' ) {
            out.append(acc);
            acc.clear();
        } else {
            acc.append(c);
        }
    }
    out.append(acc);
    return out;
}

QMap<QString, QString> Parser::parseAttrList(const QString& bracketed, int lineNo)
{
    QMap<QString, QString> res;
    const QString inner = stripOuter(bracketed.trimmed(), '[', ']');
    if( inner.isEmpty() )
        return res;
    const QStringList parts = splitAttrComma(inner);

    for( int i = 0; i < parts.size(); ++i ) {
        if( parts[i].trimmed().isEmpty() && parts.size() > 1)
            error("empty attribute entry (trailing, leading, or double comma)", lineNo);
    }

    int posIdx = 0;
    for( int i = 0; i < parts.size(); ++i ) {
        const QString p = parts[i].trimmed();
        if( p.isEmpty())
            continue;
        int eq = p.indexOf('=');
        if( eq > 0) {
            const QString key = p.left(eq).trimmed();
            // validate attribute key name
            if( !isValidIdentifier(key))
                error("invalid attribute key '" + key +
                      "'; must match IDENTIFIER (letter or underscore, then letters/digits/underscore/hyphen)", lineNo);
            res.insert(key, p.mid(eq+1).trimmed());
        } else if( posIdx == 0) {
            res.insert("positional0", p);
            ++posIdx;
        } else {
            res.insert(QString("positional%1").arg(posIdx), p);
            ++posIdx;
        }
    }
    return res;
}

Node* Parser::parse(const QString& input, const QString& path, bool fragment)
{
    errors.clear();
    dfragment = fragment;
    dlex.setInput(input);
    file = Node::fileId(path);
    return parseDocument();
}

Node* Parser::parseDocument()
{
    Node* doc = new Node(Node::K_Document);
    doc->pos = RowCol(1, 1);
    doc->file = file;

    // skip leading comments and blanks before header
    while( la(0).kind == LineTok::T_BLANK ||
           la(0).kind == LineTok::T_LINE_COMMENT ||
           la(0).kind == LineTok::T_DELIM_COMMENT) {
        if( la(0).kind == LineTok::T_LINE_COMMENT) {
            Node* c = new Node(Node::K_LineComment);
            c->pos = RowCol(la(0).lineNo, 1);
            c->file = file;
            c->text = la(0).raw.trimmed().mid(2);
            doc->add(c);
            take();
        } else if( la(0).kind == LineTok::T_DELIM_COMMENT) {
            doc->add(parseDelimited(0));
        } else {
            take();
        }
    }
    parseDocumentHeader(doc);
    skipBlankLines();

    while( !dlex.atEnd()) {
        skipBlankLines();
        if( dlex.atEnd())
            break;
        Node* b = parseBlock();
        if( !b) break;
        doc->add(b);
    }
    return doc;
}

static bool isAuthorToken(const QString& w)
{
    if( w.isEmpty() )
        return false;
    bool hasLetter = false;
    for( int i = 0; i < w.size(); ++i ) {
        const QChar c = w[i];
        if( c.isLetter() )
            hasLetter = true;
        else if( c.isDigit() || c == '_' || c == '-' || c == '.' || c == ',' ||
                 c == ';' || c == '\'' || c == '(' || c == ')' )
            ;
        else
            return false;
    }
    return hasLetter;
}

static bool looksLikeAuthorLine(const QString& s)
{
    // AuthorLine = LINE_START author-tokens [ WHITESPACE+ "<" EMAIL ">" ] LINE_END ;
    // strip optional <email> tail
    QString names = s;
    const int lt = names.indexOf('<');
    if( lt >= 0)
        names = names.left(lt).trimmed();
    if( names.isEmpty())
        return false;
    // do not mistake a revision line (vN.N...) for an author line
    if( names.size() >= 2 && names[0] == 'v' && names[1].isDigit() )
        return false;
    const QStringList words = names.split(' ', QString::SkipEmptyParts);
    if( words.isEmpty())
        return false;
    for( int i = 0; i < words.size(); ++i) {
        if( !isAuthorToken(words[i]))
            return false;
    }
    return true;
}

void Parser::parseDocumentHeader(Node* doc)
{
    // document title: = Title (level 1)
    bool hadTitle = false;
    if( !dfragment && la(0).kind == LineTok::T_SECTION && sectionLevel(la(0).raw) == 1) {
        LineTok t = take();
        doc->kv.insert("title", sectionTitle(t.raw));
        hadTitle = true;
    }

    // author and revision lines only exist when a title precedes them
    if( hadTitle && !dfragment) {
        // author line: Name [<email>]  (email optional per spec)
        if( la(0).kind == LineTok::T_TEXT) {
            const QString s = la(0).raw.trimmed();
            if( !s.startsWith(':') && looksLikeAuthorLine(s)) {
                doc->kv.insert("authorLine", s);
                take();
            }
        }

        // revision line: vN.N[, date][, remark] or ISO date YYYY-MM-DD[, remark]
        if( la(0).kind == LineTok::T_TEXT) {
            const QString s = la(0).raw.trimmed();
            const bool isIsoDate = s.size() >= 10 &&
                s[0].isDigit() && s[1].isDigit() && s[2].isDigit() && s[3].isDigit() &&
                s[4] == '-' && s[5].isDigit() && s[6].isDigit() &&
                s[7] == '-' && s[8].isDigit() && s[9].isDigit();
            if( isIsoDate ) {
                doc->kv.insert("revisionLine", s);
                take();
            } else if( s.size() >= 2 && s[0] == 'v' && s[1].isDigit()) {
                int i = 1;
                while( i < s.size() && (s[i].isDigit() || s[i] == '.'))
                    ++i;
                if( i > 1 && (i >= s.size() || s[i] == ',' || s[i] == ' ')) {
                    doc->kv.insert("revisionLine", s);
                    take();
                } else {
                    error("invalid revision line '" + s +
                          "'; expected format 'vN.N[, date][, remark]'", la(0).lineNo);
                    take();
                }
            }
        }
    }

    // document attributes: :name: value  (also :!name: / :name!: to unset)
    while( la(0).kind == LineTok::T_TEXT) {
        const QString s = la(0).raw.trimmed();
        if( !s.startsWith(':'))
            break;
        int second = s.indexOf(':', 1);
        if( second <= 1)
            break;
        QString attrName = s.mid(1, second-1).trimmed();
        const QString attrVal = s.mid(second+1).trimmed();
        // unset syntax: :!name: or :name!:
        bool unset = false;
        if( attrName.startsWith('!')) {
            unset = true;
            attrName = attrName.mid(1).trimmed();
        } else if( attrName.endsWith('!')) {
            unset = true;
            attrName = attrName.left(attrName.size()-1).trimmed();
        }
        if( !isValidIdentifier(attrName))
            error("invalid document attribute name ':" + attrName +
                  ":'; must match IDENTIFIER", la(0).lineNo);
        if( unset)
            doc->kv.remove("attr:" + attrName);
        else
            doc->kv.insert("attr:" + attrName, attrVal);
        take();
    }
}

Node* Parser::parseBlock()
{
    BlockMeta* meta = parseBlockMetaOpt();
    if( meta )
        skipBlankLines(); // block meta may be separated from its block by blank lines
    const int k = la(0).kind;

    if( meta && k == LineTok::T_EOF) {
        error("dangling block metadata (anchor/attributes/title) not followed by any block",
              meta->pos.row);
        delete meta;
        return 0;
    }

    if( FIRST_section(k))
        return parseSection(meta);
    if( k == LineTok::T_ADMONITION)
        return parseAdmonitionParagraph(meta);
    if( FIRST_list(k))
        return parseList(meta);
    if( k == LineTok::T_TABLE_DELIM)
        return parseTable(meta);
    if( FIRST_delimited(k))
        return parseDelimited(meta);
    if( k == LineTok::T_BLOCK_MACRO)
        return parseBlockMacro(meta);
    if( k == LineTok::T_DIRECTIVE)
        return parseDirective(meta);
    if( k == LineTok::T_THEMATIC || k == LineTok::T_LINE_COMMENT)
        return parseBreakOrComment(meta);
    if( k == LineTok::T_PAGEBREAK) {
        error("page break '<<<' is not supported by LeanDoc", la(0).lineNo);
        take();
        delete meta;
        return parseBlock();
    }
    if( k == LineTok::T_LIST_CONT) {
        error("list continuation '+' outside of a list context", la(0).lineNo);
        take();
        delete meta;
        return parseBlock();
    }
    if( k == LineTok::T_TEXT) {
        warnNearMissDelimiter(la(0).raw, la(0).lineNo);
        return parseParagraphOrLiteral(meta);
    }

    // unexpected token: skip and retry
    if( k != LineTok::T_EOF) {
        error("unexpected token", la(0).lineNo);
        take();
        delete meta;
        return parseBlock();
    }

    delete meta;
    return 0;
}

BlockMeta* Parser::parseBlockMetaOpt()
{
    if( !FIRST_blockMeta(la(0).kind)) return 0;

    BlockMeta* m = new BlockMeta();
    m->pos = RowCol(la(0).lineNo, 1);

    while( FIRST_blockMeta(la(0).kind)) {
        if( la(0).kind == LineTok::T_BLOCK_ANCHOR) {
            const int anchorLine = la(0).lineNo;
            const QString s = take().raw.trimmed();
            const QString inner = s.mid(2, s.size()-4);
            int comma = inner.indexOf(',');
            if( comma < 0 )
                m->anchorId = inner.trimmed();
            else {
                m->anchorId = inner.left(comma).trimmed();
                m->anchorText = inner.mid(comma+1).trimmed();
            }
            if( !m->anchorId.isEmpty() && !isValidIdentifier(m->anchorId))
                error("invalid anchor ID '" + m->anchorId +
                      "'; must match IDENTIFIER (start with letter/underscore, "
                      "then letters/digits/underscore/hyphen)", anchorLine);
        } else if( la(0).kind == LineTok::T_BLOCK_ATTRS) {
            const int attrLine = la(0).lineNo;
            const QString s = take().raw.trimmed();
            QMap<QString, QString> a = parseAttrList(s, attrLine);
            for( QMap<QString, QString>::ConstIterator it = a.constBegin(); it != a.constEnd(); ++it) {
                const QString& val = it.value();
                // handle AsciiDoc shorthand: [#id] [.role] [%option]
                if( it.key().startsWith("positional") && val.startsWith('#'))
                    m->anchorId = val.mid(1);
                else if( it.key().startsWith("positional") && val.startsWith('.'))
                    m->roles.append(val.mid(1));
                else if( it.key().startsWith("positional") && val.startsWith('%'))
                    m->attrs.insert("options", val.mid(1));
                else
                    m->attrs.insert(it.key(), val);
            }
        } else if( la(0).kind == LineTok::T_BLOCK_TITLE) {
            const QString s = take().raw.trimmed();
            m->title = s.mid(1).trimmed();
        }
    }

    return m;
}

Node* Parser::parseSection(BlockMeta* m)
{
    LineTok t = take();
    const int lvl = sectionLevel(t.raw);

    Node* n = new Node(Node::K_Section);
    n->pos = RowCol(t.lineNo, 1);
    n->file = file;
    n->meta = m;
    n->level = lvl;
    n->name = sectionTitle(t.raw);
    n->titleChildren = parseInlineContent(n->name, t.lineNo);

    while( !dlex.atEnd() ) {
        skipBlankLines();
        if( dlex.atEnd() )
            break;

        // stop if next section is same or higher level
        if( FIRST_section(la(0).kind)) {
            const int nextLvl = sectionLevel(la(0).raw);
            if( nextLvl <= lvl)
                break;
            if( nextLvl > lvl + 1)
                error("section level jumps from " + QString::number(lvl) +
                      " to " + QString::number(nextLvl) +
                      " (expected " + QString::number(lvl + 1) + ")", la(0).lineNo);
        }

        // peek past metadata to detect section end
        if( FIRST_blockMeta(la(0).kind)) {
            int off = 0;
            while( FIRST_blockMeta(la(off).kind))
                ++off;
            if( FIRST_section(la(off).kind) ) {
                const int nextLvl = sectionLevel(la(off).raw);
                if( nextLvl <= lvl)
                    break;
                // also check through metadata
                if( nextLvl > lvl + 1)
                    error("section level jumps from " + QString::number(lvl) +
                          " to " + QString::number(nextLvl) +
                          " (expected " + QString::number(lvl + 1) + ")", la(off).lineNo);
            }
        }

        if( la(0).kind == LineTok::T_TABLE_LINE) {
            error("unexpected table line outside table", la(0).lineNo);
            take();
            continue;
        }

        Node* b = parseBlock();
        if( !b )
            break;
        n->add(b);
    }
    return n;
}

static QString unsupportedBlockMacroName(const QString& line)
{
    // a double-colon macro invocation (NAME::target[...]) at block level
    const QString s = line.trimmed();
    const int dc = s.indexOf("::");
    if( dc <= 0 || !s.endsWith("]"))
        return QString();
    const QString name = s.left(dc);
    if( !isValidIdentifier(name) || name == "include")
        return QString();
    return name;
}

Node* Parser::parseParagraphOrLiteral(BlockMeta* m)
{
    bool literal = (!la(0).raw.isEmpty() && la(0).raw[0].isSpace());

    if( !literal) {
        const QString name = unsupportedBlockMacroName(la(0).raw);
        if( name == "image")
            error("block image macro 'image::' is not supported; use single-colon "
                  "'image:' as the sole content of a paragraph", la(0).lineNo);
        else if( !name.isEmpty())
            error("unsupported block macro '" + name + "::'", la(0).lineNo);
    }

    Node* p = new Node(literal ? Node::K_LiteralParagraph : Node::K_Paragraph);
    p->pos = RowCol(la(0).lineNo, 1);
    p->file = file;
    p->meta = m;

    QStringList lines;
    while( la(0).kind == LineTok::T_TEXT ||
           (!literal && !lines.isEmpty() && la(0).kind == LineTok::T_OL_ITEM &&
            la(0).raw.trimmed().startsWith("... ")) ) {
        if( literal) {
            if( la(0).raw.isEmpty() || !la(0).raw[0].isSpace() )
                break;
            lines << la(0).raw.mid(1);
        } else {
            const QString s = la(0).raw.trimmed();
            if( s.isEmpty())
                break;
            // hard line break: " +" at end of line
            if( s.endsWith(" +"))
                lines << s.left(s.size()-2) + "\n";
            else
                lines << s;
        }
        take();
        if( terminatesParagraph(la(0).kind) &&
            !(!literal && la(0).kind == LineTok::T_OL_ITEM && la(0).raw.trimmed().startsWith("... ")) )
            break;
    }

    if( literal)
        p->text = lines.join("\n");
    else
        p->children = parseInlineContent(lines.join(" "), p->pos.row);
    return p;
}

static QString joinContinuation(const QString& text, const QString& cont)
{
    // joins a wrapped line; a trailing " +" becomes a hard line break
    if( text.endsWith(" +"))
        return text.left(text.size()-2) + "\n " + cont;
    return text + " " + cont;
}

Node* Parser::parseAdmonitionParagraph(BlockMeta* m)
{
    LineTok t = take();
    const QString s = t.raw.trimmed();
    int colon = s.indexOf(':');

    Node* a = new Node(Node::K_AdmonitionParagraph);
    a->pos = RowCol(t.lineNo, 1);
    a->file = file;
    a->meta = m;
    a->name = s.left(colon);

    // a paragraph admonition runs until a blank line (or any block terminator);
    // gather the first line's text plus contiguous continuation lines.
    QStringList lines;
    QString first = s.mid(colon+1).trimmed();
    if( first.endsWith(" +"))
        first = first.left(first.size()-2) + "\n";
    lines << first;
    while( la(0).kind == LineTok::T_TEXT) {
        const QString cont = la(0).raw.trimmed();
        if( cont.isEmpty())
            break;
        if( cont.endsWith(" +"))
            lines << cont.left(cont.size()-2) + "\n";
        else
            lines << cont;
        take();
        if( terminatesParagraph(la(0).kind))
            break;
    }

    a->children = parseInlineContent(lines.join(" "), t.lineNo);
    return a;
}

Node* Parser::parseDelimited(BlockMeta* m)
{
    const LineTok::Kind k = la(0).kind;
    LineTok open = take();

    Node* b = new Node(Node::K_DelimitedBlock);
    b->pos = RowCol(open.lineNo, 1);
    b->meta = m;
    b->delimKind = tokKindToDelimKind(k);

    bool rawOnly = (k == LineTok::T_DELIM_LISTING || k == LineTok::T_DELIM_LITERAL ||
                    k == LineTok::T_DELIM_COMMENT);

    if( rawOnly) {
        QStringList lines;
        while( !dlex.atEnd() && la(0).kind != k)
            lines << take().raw;
        if( dlex.atEnd() || la(0).kind != k)
            error("unclosed delimited block ('" + open.raw.trimmed() +
                  "' opened at line " + QString::number(open.lineNo) + ")", la(0).lineNo);
        else
            take();
        b->text = lines.join("\n");
        return b;
    }

    // container block (quote, example, sidebar, open): parse children
    while( !dlex.atEnd() && la(0).kind != k) {
        skipBlankLines();
        if( la(0).kind == k || dlex.atEnd())
            break;
        Node* inner = parseBlock();
        if( !inner )
            break;
        b->add(inner);
    }
    if( dlex.atEnd() || la(0).kind != k)
        error("unclosed delimited block ('" + open.raw.trimmed() +
              "' opened at line " + QString::number(open.lineNo) + ")", la(0).lineNo);
    else
        take();
    return b;
}

Node* Parser::parseList(BlockMeta* m)
{
    Node* lst = new Node(Node::K_List);
    lst->pos = RowCol(la(0).lineNo, 1);
    lst->file = file;
    lst->meta = m;

    if( la(0).kind == LineTok::T_DESC_TERM)
        lst->listType = Node::LT_Description;
    else if( la(0).kind == LineTok::T_OL_ITEM)
        lst->listType = Node::LT_Ordered;
    else
        lst->listType = Node::LT_Unordered;

    while( true) {
        if( lst->listType == Node::LT_Description) {
            if( la(0).kind != LineTok::T_DESC_TERM)
                break;

            LineTok termTok = take();
            const QString ts = termTok.raw.trimmed();
            int c = 0;
            for( int i = ts.size()-1; i >= 0 && ts[i] == ':'; --i)
                ++c;
            QString sameLineDef;
            int defPos = 0;
            const int sc = Lexer::descTermColons(ts, &defPos);
            if( sc > 0 && defPos < ts.size() ) {
                c = sc;
                sameLineDef = ts.mid(defPos).trimmed();
            }

            if( c < 2 || c > 4 )
                error("description list nesting depth " + QString::number(c) +
                      " out of range (2..4 colons allowed)", termTok.lineNo);

            Node* item = new Node(Node::K_ListItem);
            item->pos = RowCol(termTok.lineNo, 1);
            item->file = file;
            item->level = c;
            item->name = sameLineDef.isEmpty() ? ts.left(ts.size()-c).trimmed()
                                               : ts.left(defPos-c).trimmed();
            item->titleChildren = parseInlineContent(item->name, termTok.lineNo);

            // optional definition on the same or next line(s)
            if( !sameLineDef.isEmpty() ||
                    (la(0).kind == LineTok::T_TEXT && !la(0).raw.trimmed().isEmpty())) {
                LineTok defTok = sameLineDef.isEmpty() ? la(0) : termTok;
                QString defText = sameLineDef;
                if( defText.isEmpty() ) {
                    defText = la(0).raw.trimmed();
                    take();
                }
                // collect wrapped continuation lines
                while( la(0).kind == LineTok::T_TEXT) {
                    const QString cont = la(0).raw.trimmed();
                    if( cont.isEmpty() )
                        break;
                    defText = joinContinuation(defText, cont);
                    take();
                }
                Node* defPara = new Node(Node::K_Paragraph);
                defPara->pos = RowCol(defTok.lineNo, 1);
                defPara->file = file;
                defPara->children = parseInlineContent(defText, defTok.lineNo);
                item->add(defPara);
            }

            // list continuations (repeatable)
            skipBlankLines();
            while( la(0).kind == LineTok::T_LIST_CONT) {
                take();
                skipBlankLines();
                Node* cont = FIRST_delimited(la(0).kind)
                             ? parseDelimited(0)
                             : parseParagraphOrLiteral(0);
                if( cont )
                    item->add(cont);
                skipBlankLines();
            }

            lst->add(item);
            skipBlankLines();
            continue;
        }

        // ordered / unordered
        const bool ordered = (lst->listType == Node::LT_Ordered);
        if( ordered && la(0).kind != LineTok::T_OL_ITEM )
            break;
        if( !ordered && la(0).kind != LineTok::T_UL_ITEM)
            break;

        LineTok itTok = take();
        const QString trimmedRaw = itTok.raw.trimmed();
        int lvl = 1;
        QString payload;
        if( ordered && trimmedRaw.size() >= 3 &&
            trimmedRaw[0] >= 'a' && trimmedRaw[0] <= 'z' &&
            trimmedRaw[1] == '.' && trimmedRaw[2].isSpace() ) {
            if( lst->children.isEmpty() ) {
                lst->kv.insert("list-style", "loweralpha");
                if( trimmedRaw[0] != 'a' )
                    lst->kv.insert("start", QString::number(trimmedRaw[0].unicode() - 'a' + 1));
            }
            lvl = 1;
            payload = trimmedRaw.mid(2).trimmed();
        } else {
            const QChar marker = ordered ? '.' : ((!trimmedRaw.isEmpty() && trimmedRaw[0] == '-') ? '-' : '*');
            lvl = markerLevel(itTok.raw, marker);
            payload = markerText(itTok.raw, marker);
        }

        Node* item = new Node(Node::K_ListItem);
        item->pos = RowCol(itTok.lineNo, 1);
        item->file = file;
        item->level = lvl;

        // checklist detection
        if( payload.startsWith("[*]")) {
            item->checkState = Node::CS_Intermediate;
            payload = payload.mid(3).trimmed();
        } else if( payload.startsWith("[x]")) {
            item->checkState = Node::CS_Checked;
            payload = payload.mid(3).trimmed();
        } else if( payload.startsWith("[ ]")) {
            item->checkState = Node::CS_Unchecked;
            payload = payload.mid(3).trimmed();
        }

        // collect wrapped lines belonging to the same paragraph
        while( la(0).kind == LineTok::T_TEXT) {
            const QString cont = la(0).raw.trimmed();
            if( cont.isEmpty() )
                break;
            payload = joinContinuation(payload, cont);
            take();
        }

        Node* headPara = new Node(Node::K_Paragraph);
        headPara->pos = RowCol(itTok.lineNo, 1);
        headPara->file = file;
        headPara->children = parseInlineContent(payload, itTok.lineNo);
        item->add(headPara);

        // indented nested unordered list inside an ordered list item
        if( ordered && la(0).kind == LineTok::T_UL_ITEM &&
            !la(0).raw.isEmpty() && la(0).raw[0].isSpace() ) {
            Node* nested = parseList(0);
            if( nested )
                item->add(nested);
        }

        // list continuations (repeatable)
        skipBlankLines();
        while( la(0).kind == LineTok::T_LIST_CONT) {
            take();
            skipBlankLines();
            Node* cont = parseBlock();
            if( cont) item->add(cont);
            skipBlankLines();
        }

        lst->add(item);
        skipBlankLines();
    }

    return lst;
}

// span specifier such as 2+ or .2+ at the end of the text before a |
static bool endsWithSpanSpec(const QString& text)
{
    static const QRegExp re("(^|\\s)(\\d+\\+|\\.\\d+\\+|\\d+\\.\\d+\\+)[<^>]?(\\.[<^>])?[adehlmsv]?$");
    return re.indexIn(text) >= 0;
}

int Parser::readCells(const LineTok& rowTok, QStringList& texts, QList<int>& lines)
{
    const QStringList parts = splitUnescapedPipe(rowTok.raw.trimmed());
    if( !parts.first().isEmpty() ) {
        // text before the first | continues the previous cell
        if( texts.isEmpty() )
            error("table content before the first cell", rowTok.lineNo);
        else if( texts.last().isEmpty() )
            texts.last() = parts.first();
        else
            texts.last() = joinContinuation(texts.last(), parts.first());
    }
    for( int i = 1; i < parts.size(); ++i) {
        if( i + 1 < parts.size() && endsWithSpanSpec(parts[i]) )
            error("cell specifiers are not yet supported", rowTok.lineNo);
        texts.append(parts[i]);
        lines.append(rowTok.lineNo);
    }
    return parts.size() - 1;
}

static bool hasCellSpec(const QString& line)
{
    static const QRegExp re("^(\\d+\\*|\\d+\\+|\\.\\d+\\+|\\d+\\.\\d+\\+)?[<^>]?(\\.[<^>])?[adehlmsv]?\\|");
    return re.indexIn(line) == 0 && re.matchedLength() > 1;
}


static int colsCount(const BlockMeta* m)
{
    if( !m || !m->attrs.contains("cols"))
        return 0;
    QString v = m->attrs.value("cols");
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

Node* Parser::parseTable(BlockMeta* m)
{
    LineTok open = la(0);
    if( !expect(LineTok::T_TABLE_DELIM, "table")) {
        delete m;
        return 0;
    }

    Node* t = new Node(Node::K_Table);
    t->pos = RowCol(open.lineNo, 1);
    t->file = file;
    t->meta = m;

    // collect all cells into a flat list; track first blank-line position
    // and max cells-per-line (for column count fallback)
    QStringList cellTexts;
    QList<int> cellLines;
    int firstBlankPos = -1; // cell index at which first blank line after cells occurs
    int firstLineCells = 0; // cells produced by the first TABLE_LINE
    bool seenCell = false;
    bool closed = false;

    while( !dlex.atEnd()) {
        if( la(0).kind == LineTok::T_TABLE_DELIM) {
            take();
            closed = true;
            break;
        }
        if( la(0).kind == LineTok::T_BLANK) {
            if( seenCell && firstBlankPos < 0)
                firstBlankPos = cellTexts.size();
            take();
            continue;
        }
        if( hasCellSpec(la(0).raw.trimmed()) )
            error("cell specifiers are not yet supported", la(0).lineNo);
        const int n = readCells(la(0), cellTexts, cellLines);
        if( !seenCell && n > 0 ) {
            firstLineCells = n;
            seenCell = true;
        }
        take();
    }
    if( !closed )
        error("unterminated table", open.lineNo);

    QList<Node*> allCells;
    for( int i = 0; i < cellTexts.size(); ++i) {
        Node* cell = new Node(Node::K_TableCell);
        cell->pos = RowCol(cellLines[i], 1);
        cell->file = file;
        cell->children = parseInlineContent(cellTexts[i], cellLines[i]);
        allCells.append(cell);
    }

    if( allCells.isEmpty())
        return t;

    // determine column count: cols attribute > header row boundary > first line cells
    int nCols = colsCount(m);
    if( nCols <= 0 && firstBlankPos > 0 && firstBlankPos < allCells.size() )
        nCols = firstBlankPos;
    if( nCols <= 0 && firstLineCells > 0)
        nCols = firstLineCells;
    if( nCols <= 0)
        nCols = allCells.size(); // single-row table

    if( allCells.size() % nCols != 0)
        error("cell count not evenly divisible by column count", open.lineNo);

    // group cells into rows
    const int nRows = nCols > 0 ? allCells.size() / nCols : 0;
    int off = 0;
    for( int r = 0; r < nRows; ++r) {
        Node* row = new Node(Node::K_TableRow);
        row->pos = allCells[off]->pos;
        row->file = file;
        for( int c = 0; c < nCols && off < allCells.size(); ++c)
            row->add(allCells[off++]);
        t->add(row);
    }

    // blank line after first row promotes it to header
    if( firstBlankPos == nCols && firstBlankPos < allCells.size() )
        t->kv.insert("header", "true");

    return t;
}

Node* Parser::parseBlockMacro(BlockMeta* m)
{
    LineTok t = take();
    const QString s = t.raw.trimmed();
    int p = s.indexOf("::");

    Node* n = new Node(Node::K_BlockMacro);
    n->pos = RowCol(t.lineNo, 1);
    n->file = file;
    n->meta = m;
    n->name = s.left(p);
    n->target = s.mid(p+2);
    return n;
}

Node* Parser::parseDirective(BlockMeta* m)
{
    LineTok t = take();
    const QString s = t.raw.trimmed();
    int p = s.indexOf("::");

    Node* n = new Node(Node::K_Directive);
    n->pos = RowCol(t.lineNo, 1);
    n->file = file;
    n->meta = m;
    n->name = s.left(p);
    n->text = s.mid(p+2);

    if( n->name == "ifeval")
        error("'ifeval' directive is not supported by LeanDoc", t.lineNo);

    // ifdef/ifndef: collect body until endif::
    if( n->name == "ifdef" || n->name == "ifndef" || n->name == "ifeval") {
        while( !dlex.atEnd()) {
            skipBlankLines();
            if( la(0).kind == LineTok::T_DIRECTIVE) {
                const QString ds = la(0).raw.trimmed();
                if( ds.startsWith("endif::")) {
                    LineTok endTok = take();
                    int ep = ds.indexOf("::");
                    Node* endNode = new Node(Node::K_Directive);
                    endNode->pos = RowCol(endTok.lineNo, 1);
                    endNode->file = file;
                    endNode->name = ds.left(ep);
                    endNode->text = ds.mid(ep+2);
                    n->add(endNode);
                    break;
                }
            }
            if( dlex.atEnd() )
                break;
            Node* body = parseBlock();
            if( !body)
                break;
            n->add(body);
        }
    }

    return n;
}

Node* Parser::parseBreakOrComment(BlockMeta* m)
{
    if( la(0).kind == LineTok::T_LINE_COMMENT) {
        LineTok t = take();
        Node* c = new Node(Node::K_LineComment);
        c->pos = RowCol(t.lineNo, 1);
        c->file = file;
        c->meta = m;
        c->text = t.raw.trimmed().mid(2);
        return c;
    }
    if( la(0).kind == LineTok::T_THEMATIC) {
        LineTok t = take();
        Node* b = new Node(Node::K_ThematicBreak);
        b->pos = RowCol(t.lineNo, 1);
        b->file = file;
        b->meta = m;
        return b;
    }
    if( la(0).kind == LineTok::T_PAGEBREAK) {
        LineTok t = take();
        Node* pb = new Node(Node::K_PageBreak);
        pb->pos = RowCol(t.lineNo, 1);
        pb->file = file;
        pb->meta = m;
        return pb;
    }
    delete m;
    return 0;
}

QList<Node*> Parser::parseInlineContent(const QString& s, int lineNo)
{
    return parseInlineContentRec(s, lineNo, 0);
}

void Parser::pushText(QList<Node*>& out, const QString& t, int lineNo)
{
    if( t.isEmpty() )
        return;
    Node* n = new Node(Node::K_Text);
    n->pos = RowCol(lineNo, 1);
    n->file = file;
    n->text = t;
    out.append(n);
}

QList<Node*> Parser::parseInlineContentRec(const QString& s, int lineNo, int depth)
{
    QList<Node*> out;
    if( depth > 8) {
        pushText(out, s, lineNo);
        return out;
    }

    QString acc;
    int i = 0;
    while( i < s.size()) {

        // escape: \CHAR produces literal CHAR for markup-significant CHAR
        if( s[i] == '\\' && i + 1 < s.size() && isEscapable(s[i+1])) {
            acc.append(s[i+1]);
            i += 2;
            continue;
        }

        // hard line break: embedded \n from " +" continuation
        if( s[i] == '\n') {
            pushText(out, acc, lineNo); acc.clear();
            Node* br = new Node(Node::K_LineBreak);
            br->pos = RowCol(lineNo, 1);
            br->file = file;
            out.append(br);
            ++i;
            continue;
        }

        // attribute reference {name}
        if( s[i] == '{') {
            int j = s.indexOf('}', i+1);
            if( j > i+1) {
                pushText(out, acc, lineNo); acc.clear();
                Node* ar = new Node(Node::K_AttrRef);
                ar->pos = RowCol(lineNo, 1);
                ar->file = file;
                ar->name = s.mid(i+1, j-(i+1));
                out.append(ar);
                i = j + 1;
                continue;
            }
        }

        // cross-reference <<id,text>>
        if( matchAt(s, i, "<<", 2)) {
            int j = findDelim(s, i+2, ">>", 2);
            if( j > i+2) {
                pushText(out, acc, lineNo); acc.clear();
                Node* xr = new Node(Node::K_Xref);
                xr->pos = RowCol(lineNo, 1);
                xr->file = file;
                const QString inner = s.mid(i+2, j-(i+2));
                int comma = inner.indexOf(',');
                if( comma < 0)
                    xr->target = inner.trimmed();
                else {
                    xr->target = inner.left(comma).trimmed();
                    xr->children = parseInlineContentRec(inner.mid(comma+1).trimmed(), lineNo, depth+1);
                }
                out.append(xr);
                i = j + 2;
                continue;
            }
        }

        // bibliography anchor [[[id,reftext]]] (must check before [[id]])
        if( matchAt(s, i, "[[[", 3)) {
            int j = findDelim(s, i+3, "]]]", 3);
            if( j > i+3) {
                pushText(out, acc, lineNo); acc.clear();
                Node* an = new Node(Node::K_BiblioAnchor);
                an->pos = RowCol(lineNo, 1);
                an->file = file;
                splitAnchor(s.mid(i+3, j-(i+3)), an);
                out.append(an);
                i = j + 3;
                continue;
            }
        }

        // inline anchor [[id,reftext]]
        if( matchAt(s, i, "[[", 2)) {
            int j = findDelim(s, i+2, "]]", 2);
            if( j > i+2) {
                pushText(out, acc, lineNo); acc.clear();
                Node* an = new Node(Node::K_AnchorInline);
                an->pos = RowCol(lineNo, 1);
                an->file = file;
                splitAnchor(s.mid(i+2, j-(i+2)), an);
                out.append(an);
                i = j + 2;
                continue;
            }
        }

        // URL autolink
        if( isUrlSchemeStart(s, i)) {
            pushText(out, acc, lineNo); acc.clear();
            int j = i;
            while( j < s.size() && !s[j].isSpace() && s[j] != '[')
                ++j;
            while( j > i ) {
                const QChar c = s[j-1];
                if( c == '.' || c == ',' || c == ';' || c == ':' || c == '!' || c == '?' )
                    --j;
                else if( c == ')' && !s.mid(i, j-i-1).contains('(') )
                    --j;
                else
                    break;
            }
            Node* lk = new Node(Node::K_Link);
            lk->pos = RowCol(lineNo, 1);
            lk->file = file;
            lk->target = s.mid(i, j-i);
            // URL[text]
            if( j < s.size() && s[j] == '[') {
                int rb = s.indexOf(']', j+1);
                if( rb > j) {
                    lk->children = parseInlineContentRec(s.mid(j+1, rb-(j+1)), lineNo, depth+1);
                    j = rb + 1;
                }
            }
            out.append(lk);
            i = j;
            continue;
        }

        // bare email address
        const int el = emailLen(s, i);
        if( el > 0 ) {
            pushText(out, acc, lineNo); acc.clear();
            Node* lk = new Node(Node::K_Link);
            lk->pos = RowCol(lineNo, 1);
            lk->file = file;
            lk->target = "mailto:" + s.mid(i, el);
            pushText(lk->children, s.mid(i, el), lineNo);
            out.append(lk);
            i += el;
            continue;
        }

        // inline macro: name:target[attrs]
        if( s[i].isLetter()) {
            int colon = s.indexOf(':', i);
            if( colon > i && colon + 1 < s.size() && s[colon+1] != ':' && s[colon+1] != ' ') {
                const QString macroName = s.mid(i, colon-i);

                if( isInlineMacroName(macroName)) {
                    int lb = s.indexOf('[', colon+1);

                    if( lb > colon && lb < s.size()) {
                        int rb = s.indexOf(']', lb+1);
                        if( macroName == "latexmath")
                            while( rb > 0 && s[rb-1] == '\\' )
                                rb = s.indexOf(']', rb+1);

                        if( rb > lb) {
                            pushText(out, acc, lineNo); acc.clear();
                            Node* mn = new Node(Node::K_InlineMacro);
                            mn->pos = RowCol(lineNo, 1);
                            mn->file = file;
                            mn->name = macroName;
                            mn->target = s.mid(colon+1, lb-(colon+1));
                            const QString inner = s.mid(lb+1, rb-(lb+1));
                            // image attributes (alt,width,height) are positional data, not inline content: keep them raw
                            if( macroName == "image")
                                mn->text = inner;
                            else if( macroName == "latexmath")
                                mn->text = QString(inner).replace("\\]", "]");
                            else if( !inner.isEmpty())
                                mn->children = parseInlineContentRec(inner, lineNo, depth+1);
                            out.append(mn);
                            i = rb + 1;
                            continue;
                        }
                    }
                }
            }
        }

        // index terms ((visible)) and (((hidden)))
        if( matchAt(s, i, "(((", 3)) {
            int j = findDelim(s, i+3, ")))", 3);
            if( j > i+3) {
                i = j + 3;
                continue;
            }
        }
        if( matchAt(s, i, "((", 2)) {
            int j = findDelim(s, i+2, "))", 2);
            if( j > i+2) {
                pushText(out, acc, lineNo); acc.clear();
                out += parseInlineContentRec(s.mid(i+2, j-(i+2)), lineNo, depth+1);
                i = j + 2;
                continue;
            }
        }

        // smart quotes
        if( (s[i] == '"' || s[i] == '\'') && i + 1 < s.size() && s[i+1] == '`' ) {
            const int j = findSmartQuoteClose(s, i);
            if( j > 0 ) {
                const bool dq = s[i] == '"';
                pushText(out, acc, lineNo); acc.clear();
                pushText(out, QString(QChar(dq ? 0x201C : 0x2018)), lineNo);
                out += parseInlineContentRec(s.mid(i+2, j-(i+2)), lineNo, depth+1);
                acc.append(QChar(dq ? 0x201D : 0x2019));
                i = j + 2;
                continue;
            }
        }

        // formatting delimiters (table-driven), optionally preceded by a role [.name]
        {
            const int rl = rolePrefixLen(s, i);
            int j = -1;
            const int d = matchInlineDelim(s, i + rl, &j);
            if( d >= 0 ) {
                const InlineDelim& dl = inlineDelims[d];
                pushText(out, acc, lineNo); acc.clear();
                Node* n = new Node(dl.kind);
                n->pos = RowCol(lineNo, 1);
                n->file = file;
                if( rl > 0 )
                    n->kv.insert("role", s.mid(i+2, rl-3));
                const int start = i + rl + dl.openLen;
                const QString inner = s.mid(start, j - start);
                if( dl.recurse)
                    n->children = parseInlineContentRec(inner, lineNo, depth+1);
                else
                {
                    QString txt = inner;
                    if( dl.kind == Node::K_Monospace )
                    {
                        if( txt.contains("\\(") )
                        {
                            txt.replace("\\(C)", "(C)");
                            txt.replace("\\(R)", "(R)");
                            txt.replace("\\(TM)", "(TM)");
                        }
                        if( txt.contains("\\[[") )
                            txt.replace("\\[[", "[[");
                    }
                    n->text = txt;
                }
                out.append(n);
                i = j + dl.closeLen;
                continue;
            }
        }

        // default: accumulate character
        acc.append(s[i]);
        ++i;
    }

    pushText(out, acc, lineNo);
    return out;
}

void Parser::warnNearMissDelimiter(const QString& raw, int lineNo)
{
    // warn on lines that look like delimiters but have wrong length
    const QString s = raw.trimmed();
    if( s.size() < 3)
        return;

    struct { QChar ch; const char* name; int exact; } pats[] = {
        { '-', "listing (----)", 4 },
        { '.', "literal (....)", 4 },
        { '_', "quote (____)", 4 },
        { '=', "example (====)", 4 },
        { '*', "sidebar (****)", 4 },
        { '/', "comment (////)", 4 }
    };
    const int npats = (int)(sizeof(pats) / sizeof(pats[0]));

    // check if entire line is one repeated char
    bool uniform = true;
    for( int i = 1; i < s.size(); ++i) {
        if( s[i] != s[0]) { uniform = false; break; }
    }
    if( !uniform)
        return;

    for( int p = 0; p < npats; ++p) {
        if( s[0] == pats[p].ch && s.size() != pats[p].exact && s.size() >= 3) {
            error("line of " + QString::number(s.size()) + " '" + s[0] +
                  "' characters looks like a " + pats[p].name +
                  " delimiter but has wrong length (expected exactly " +
                  QString::number(pats[p].exact) + ")", lineNo);
            return;
        }
    }
}
