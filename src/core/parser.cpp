#include "parser.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <set>

namespace tq {

namespace {

const std::set<std::string, std::less<>>& keywords() {
    static const std::set<std::string, std::less<>> k = {
        "ALL",     "ANALYZE", "AND",     "AS",      "ASC",       "BEGIN",   "BETWEEN", "BY",       "CASE",    "CAST",
        "COLLATE", "COMMIT",  "CREATE",  "CROSS",   "DEFAULT",   "DELETE",  "DESC",    "DISTINCT", "DROP",    "ELSE",
        "END",     "ESCAPE",  "EXCEPT",  "EXISTS",  "EXPLAIN",   "FROM",    "GLOB",    "GROUP",    "HAVING",  "IF",
        "IN",      "INDEX",   "INNER",   "INSERT",  "INTERSECT", "INTO",    "IS",      "ISNULL",   "JOIN",    "KEY",
        "LEFT",    "LIKE",    "LIMIT",   "NATURAL", "NOT",       "NOTNULL", "NULL",    "OFFSET",   "ON",      "OR",
        "ORDER",   "OUTER",   "PRIMARY", "REPLACE", "ROLLBACK",  "SELECT",  "SET",     "TABLE",    "THEN",    "TRANSACTION",
        "UNION",   "UNIQUE",  "UPDATE",  "USING",   "VALUES",    "VIEW",    "WHEN",    "WHERE",    "REINDEX", "CHECKPOINT"};
    return k;
}

std::string upper(std::string_view s) {
    std::string u(s);
    std::transform(u.begin(), u.end(), u.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return u;
}

bool identStart(char c) {
    return std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '_' || (static_cast<unsigned char>(c) >= 0x80);
}
bool identChar(char c) {
    return identStart(c) || std::isdigit(static_cast<unsigned char>(c)) != 0 || c == '$';
}

}  // namespace

bool isKeyword(std::string_view u) {
    return keywords().count(u) != 0;
}

std::vector<Token> tokenize(std::string_view s) {
    std::vector<Token> out;
    std::size_t i = 0;
    auto err = [&](const std::string& msg) { throw SqlError(msg + " at offset " + std::to_string(i)); };
    while (i < s.size()) {
        const char c = s[i];
        if (std::isspace(static_cast<unsigned char>(c)) != 0) {
            ++i;
            continue;
        }
        if (c == '-' && i + 1 < s.size() && s[i + 1] == '-') {
            while (i < s.size() && s[i] != '\n') ++i;
            continue;
        }
        if (c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
            const auto end = s.find("*/", i + 2);
            i = end == std::string_view::npos ? s.size() : end + 2;
            continue;
        }
        Token t;
        t.pos = i;
        if ((c == 'x' || c == 'X') && i + 1 < s.size() && s[i + 1] == '\'') {
            const auto end = s.find('\'', i + 2);
            if (end == std::string_view::npos) err("unterminated blob literal");
            t.type = Tok::Blob;
            t.text = std::string(s.substr(i + 2, end - i - 2));
            if (t.text.size() % 2 != 0 ||
                !std::all_of(t.text.begin(), t.text.end(), [](unsigned char ch) { return std::isxdigit(ch) != 0; }))
                err("malformed blob literal");
            i = end + 1;
        } else if (identStart(c)) {
            std::size_t j = i;
            while (j < s.size() && identChar(s[j])) ++j;
            const auto word = s.substr(i, j - i);
            const auto u = upper(word);
            if (isKeyword(u)) {
                t.type = Tok::Keyword;
                t.text = u;
            } else {
                t.type = Tok::Ident;
                t.text = std::string(word);
            }
            i = j;
        } else if (std::isdigit(static_cast<unsigned char>(c)) != 0 ||
                   (c == '.' && i + 1 < s.size() && std::isdigit(static_cast<unsigned char>(s[i + 1])) != 0)) {
            std::size_t j = i;
            if (c == '0' && j + 1 < s.size() && (s[j + 1] == 'x' || s[j + 1] == 'X')) {
                j += 2;
                while (j < s.size() && std::isxdigit(static_cast<unsigned char>(s[j])) != 0) ++j;
            } else {
                while (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j])) != 0) ++j;
                if (j < s.size() && s[j] == '.') {
                    ++j;
                    while (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j])) != 0) ++j;
                }
                if (j < s.size() && (s[j] == 'e' || s[j] == 'E')) {
                    std::size_t k = j + 1;
                    if (k < s.size() && (s[k] == '+' || s[k] == '-')) ++k;
                    if (k < s.size() && std::isdigit(static_cast<unsigned char>(s[k])) != 0) {
                        j = k;
                        while (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j])) != 0) ++j;
                    }
                }
            }
            t.type = Tok::Number;
            t.text = std::string(s.substr(i, j - i));
            i = j;
        } else if (c == '\'') {
            std::string v;
            std::size_t j = i + 1;
            while (true) {
                if (j >= s.size()) err("unterminated string");
                if (s[j] == '\'') {
                    if (j + 1 < s.size() && s[j + 1] == '\'') {
                        v += '\'';
                        j += 2;
                        continue;
                    }
                    break;
                }
                v += s[j++];
            }
            t.type = Tok::String;
            t.text = v;
            i = j + 1;
        } else if (c == '"' || c == '`' || c == '[') {
            const char close = c == '[' ? ']' : c;
            std::string v;
            std::size_t j = i + 1;
            while (true) {
                if (j >= s.size()) err("unterminated identifier");
                if (s[j] == close) {
                    if (close != ']' && j + 1 < s.size() && s[j + 1] == close) {
                        v += close;
                        j += 2;
                        continue;
                    }
                    break;
                }
                v += s[j++];
            }
            t.type = Tok::Ident;
            t.text = v;
            i = j + 1;
        } else {
            static const char* ops[] = {"<=", ">=", "<>", "!=", "==", "||", "<<", ">>", "(", ")", ",", ";", ".",
                                        "*",  "+",  "-",  "/",  "%",  "=",  "<",  ">",  "&", "|", "~", "?"};
            bool matched = false;
            for (const char* op : ops) {
                const std::string_view o(op);
                if (s.substr(i, o.size()) == o) {
                    t.type = Tok::Op;
                    t.text = std::string(o);
                    i += o.size();
                    matched = true;
                    break;
                }
            }
            if (!matched) err(std::string("unexpected character '") + c + "'");
        }
        t.len = i - t.pos;
        out.push_back(std::move(t));
    }
    Token end;
    end.pos = s.size();
    out.push_back(end);
    return out;
}

std::vector<std::string> splitStatements(std::string_view s) {
    std::vector<std::string> out;
    std::size_t start = 0;
    std::size_t i = 0;
    auto flush = [&](std::size_t end) {
        std::string stmt(s.substr(start, end - start));
        const auto first = stmt.find_first_not_of(" \t\r\n");
        if (first != std::string::npos) {
            const auto last = stmt.find_last_not_of(" \t\r\n");
            stmt = stmt.substr(first, last - first + 1);
            // Skip statements that are only comments.
            bool onlyComments = true;
            try {
                onlyComments = tokenize(stmt).size() <= 1;
            } catch (const SqlError&) {
                onlyComments = false;
            }
            if (!onlyComments) out.push_back(stmt);
        }
    };
    while (i < s.size()) {
        const char c = s[i];
        if (c == '\'' || c == '"' || c == '`' || c == '[') {
            const char close = c == '[' ? ']' : c;
            ++i;
            while (i < s.size() && s[i] != close) ++i;
            ++i;
            continue;
        }
        if (c == '-' && i + 1 < s.size() && s[i + 1] == '-') {
            while (i < s.size() && s[i] != '\n') ++i;
            continue;
        }
        if (c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
            const auto end = s.find("*/", i + 2);
            i = end == std::string_view::npos ? s.size() : end + 2;
            continue;
        }
        if (c == ';') {
            flush(i);
            start = i + 1;
        }
        ++i;
    }
    flush(s.size());
    return out;
}

// ---------------------------------------------------------------------------------------------

ExprPtr makeLiteral(Value v) {
    auto e = std::make_shared<Expr>();
    e->kind = ExprKind::Literal;
    e->value = std::move(v);
    return e;
}

ExprPtr makeColumn(std::string table, std::string name) {
    auto e = std::make_shared<Expr>();
    e->kind = ExprKind::Column;
    e->table = std::move(table);
    e->name = std::move(name);
    return e;
}

ExprPtr makeBinary(std::string op, ExprPtr l, ExprPtr r) {
    auto e = std::make_shared<Expr>();
    e->kind = ExprKind::Binary;
    e->name = std::move(op);
    e->args = {std::move(l), std::move(r)};
    return e;
}

ExprPtr makeUnary(std::string op, ExprPtr x) {
    auto e = std::make_shared<Expr>();
    e->kind = ExprKind::Unary;
    e->name = std::move(op);
    e->args = {std::move(x)};
    return e;
}

namespace {

std::string lowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

}  // namespace

bool sameExpr(const Expr& a, const Expr& b) {
    if (a.kind != b.kind || a.args.size() != b.args.size() || a.negated != b.negated || a.distinct != b.distinct || a.star != b.star)
        return false;
    if (a.select || b.select) return a.select == b.select;
    switch (a.kind) {
        case ExprKind::Literal:
            if (a.value.type() != b.value.type() || Value::compare(a.value, b.value) != 0) return false;
            break;
        case ExprKind::Column:
            if (lowerCopy(a.name) != lowerCopy(b.name)) return false;
            if (!a.table.empty() && !b.table.empty() && lowerCopy(a.table) != lowerCopy(b.table)) return false;
            break;
        case ExprKind::Slot:
        case ExprKind::AggRef:
            if (a.slot != b.slot || a.depth != b.depth) return false;
            break;
        default:
            if (lowerCopy(a.name) != lowerCopy(b.name)) return false;
    }
    for (std::size_t i = 0; i < a.args.size(); ++i) {
        if (!a.args[i] || !b.args[i]) {
            if (a.args[i] != b.args[i]) return false;
            continue;
        }
        if (!sameExpr(*a.args[i], *b.args[i])) return false;
    }
    return true;
}

std::string Expr::toString() const {
    auto arg = [this](std::size_t i) { return i < args.size() && args[i] ? args[i]->toString() : std::string("?"); };
    switch (kind) {
        case ExprKind::Literal:
            if (value.type() == Type::Text) return "'" + value.asText() + "'";
            return value.display();
        case ExprKind::Column: return table.empty() ? name : table + "." + name;
        case ExprKind::Unary: return name == "NOT" ? "NOT " + arg(0) : name + arg(0);
        case ExprKind::Binary: return "(" + arg(0) + " " + name + " " + arg(1) + ")";
        case ExprKind::Between: return arg(0) + (negated ? " NOT" : "") + " BETWEEN " + arg(1) + " AND " + arg(2);
        case ExprKind::InList: {
            std::string s = arg(0) + (negated ? " NOT IN (" : " IN (");
            for (std::size_t i = 1; i < args.size(); ++i) s += (i > 1 ? ", " : "") + arg(i);
            return s + ")";
        }
        case ExprKind::InSelect: return arg(0) + (negated ? " NOT IN (subquery)" : " IN (subquery)");
        case ExprKind::Exists: return negated ? "NOT EXISTS (subquery)" : "EXISTS (subquery)";
        case ExprKind::Subquery: return "(subquery)";
        case ExprKind::Function: {
            std::string s = name + "(";
            if (star) return s + "*)";
            if (distinct) s += "DISTINCT ";
            for (std::size_t i = 0; i < args.size(); ++i) s += (i > 0 ? ", " : "") + arg(i);
            return s + ")";
        }
        case ExprKind::Case: return "CASE ... END";
        case ExprKind::Cast: return "CAST(" + arg(0) + " AS " + name + ")";
        case ExprKind::IsNull: return arg(0) + (negated ? " IS NOT NULL" : " IS NULL");
        case ExprKind::Like: return arg(0) + (negated ? " NOT" : "") + (glob ? " GLOB " : " LIKE ") + arg(1);
        case ExprKind::Slot: return depth == 0 ? "#" + std::to_string(slot) : "outer#" + std::to_string(slot);
        case ExprKind::AggRef: return "agg#" + std::to_string(slot);
    }
    return "?";
}

namespace {

class Parser {
public:
    Parser(std::string_view sql) : sql_(sql), toks_(tokenize(sql)) {}

    Statement statement() {
        Statement st;
        if (kw("EXPLAIN")) {
            st.explain = true;
            if (kw("ANALYZE")) st.explainAnalyze = true;
        }
        const std::size_t startPos = peek().pos;
        if (peekKw("SELECT") || peekKw("VALUES") || peekOp("(")) {
            st.kind = StmtKind::Select;
            st.select = select();
        } else if (kw("INSERT") || peekKw("REPLACE")) {
            insert(st);
        } else if (kw("UPDATE")) {
            update(st);
        } else if (kw("DELETE")) {
            expectKw("FROM");
            st.kind = StmtKind::Delete;
            st.table = name();
            if (kw("WHERE")) st.where = expr();
        } else if (kw("CREATE")) {
            create(st);
        } else if (kw("DROP")) {
            st.kind = StmtKind::Drop;
            if (kw("TABLE"))
                st.dropKind = "TABLE";
            else if (kw("INDEX"))
                st.dropKind = "INDEX";
            else if (kw("VIEW"))
                st.dropKind = "VIEW";
            else
                fail("expected TABLE, INDEX or VIEW");
            if (kw("IF")) {
                expectKw("EXISTS");
                st.ifExists = true;
            }
            st.name = name();
        } else if (kw("BEGIN")) {
            st.kind = StmtKind::Begin;
            if (peek().type == Tok::Ident) advance();  // DEFERRED / IMMEDIATE
            kw("TRANSACTION");
        } else if (kw("COMMIT") || identIs("END")) {
            st.kind = StmtKind::Commit;
            kw("TRANSACTION");
        } else if (kw("ROLLBACK")) {
            st.kind = StmtKind::Rollback;
            kw("TRANSACTION");
        } else if (kw("ANALYZE")) {
            st.kind = StmtKind::Analyze;
            if (peek().type == Tok::Ident) st.name = name();
        } else if (kw("CHECKPOINT")) {
            st.kind = StmtKind::Checkpoint;
        } else if (kw("REINDEX")) {
            st.kind = StmtKind::Reindex;
            if (peek().type == Tok::Ident) st.name = name();
        } else {
            fail("unsupported statement");
        }
        (void)startPos;
        opt(";");
        if (peek().type != Tok::End) fail("unexpected text after the statement");
        st.sql = std::string(sql_);
        return st;
    }

    SelectPtr select() {
        auto s = std::make_shared<Select>();
        s->cores.push_back(core());
        while (true) {
            if (kw("UNION")) {
                s->ops.push_back(kw("ALL") ? CompoundOp::UnionAll : CompoundOp::Union);
            } else if (kw("INTERSECT")) {
                s->ops.push_back(CompoundOp::Intersect);
            } else if (kw("EXCEPT")) {
                s->ops.push_back(CompoundOp::Except);
            } else {
                break;
            }
            s->cores.push_back(core());
        }
        if (kw("ORDER")) {
            expectKw("BY");
            do {
                OrderTerm t;
                t.expr = expr();
                if (kw("COLLATE")) advance();
                if (kw("DESC"))
                    t.desc = true;
                else
                    kw("ASC");
                s->orderBy.push_back(std::move(t));
            } while (opt(","));
        }
        if (kw("LIMIT")) {
            s->limit = expr();
            if (kw("OFFSET"))
                s->offset = expr();
            else if (opt(",")) {
                s->offset = s->limit;
                s->limit = expr();
            }
        }
        return s;
    }

    ExprPtr expr() { return orExpr(); }
    bool atEnd() { return peek().type == Tok::End || peekOp(";"); }

private:
    const Token& peek(std::size_t k = 0) const { return toks_[std::min(pos_ + k, toks_.size() - 1)]; }
    const Token& advance() { return toks_[std::min(pos_++, toks_.size() - 1)]; }
    bool peekKw(const char* k, std::size_t at = 0) const { return peek(at).type == Tok::Keyword && peek(at).text == k; }
    bool peekOp(const char* o, std::size_t at = 0) const { return peek(at).type == Tok::Op && peek(at).text == o; }
    bool kw(const char* k) {
        if (!peekKw(k)) return false;
        ++pos_;
        return true;
    }
    bool identIs(const char* word) {
        if (peek().type == Tok::Ident && upper(peek().text) == word) {
            ++pos_;
            return true;
        }
        return false;
    }
    bool opt(const char* o) {
        if (!peekOp(o)) return false;
        ++pos_;
        return true;
    }
    [[noreturn]] void fail(const std::string& msg) const {
        const auto& t = peek();
        std::string near =
            t.type == Tok::End ? "end of input" : "'" + std::string(sql_.substr(t.pos, std::min<std::size_t>(t.len, 30))) + "'";
        throw SqlError(msg + " near " + near);
    }
    void expectKw(const char* k) {
        if (!kw(k)) fail(std::string("expected ") + k);
    }
    void expect(const char* o) {
        if (!opt(o)) fail(std::string("expected '") + o + "'");
    }
    std::string name() {
        const auto& t = peek();
        if (t.type == Tok::Ident || t.type == Tok::String) {
            ++pos_;
            return t.text;
        }
        // A few keywords are commonly used as names.
        if (t.type == Tok::Keyword && (t.text == "KEY" || t.text == "INDEX" || t.text == "REPLACE")) {
            ++pos_;
            return lowerCopy(t.text);
        }
        fail("expected a name");
    }

    SelectCore core() {
        SelectCore c;
        if (kw("VALUES")) {
            do {
                expect("(");
                std::vector<ExprPtr> row;
                do row.push_back(expr());
                while (opt(","));
                expect(")");
                c.values.push_back(std::move(row));
            } while (opt(","));
            return c;
        }
        if (peekOp("(")) {
            // Parenthesised select as a compound member is not standard; treat as error for clarity.
            fail("expected SELECT");
        }
        expectKw("SELECT");
        if (kw("DISTINCT"))
            c.distinct = true;
        else
            kw("ALL");
        do {
            ResultColumn rc;
            if (opt("*")) {
                rc.star = true;
            } else if ((peek().type == Tok::Ident) && peekOp(".", 1) && peekOp("*", 2)) {
                rc.star = true;
                rc.starTable = advance().text;
                pos_ += 2;
            } else {
                rc.expr = expr();
                if (kw("AS"))
                    rc.alias = name();
                else if (peek().type == Tok::Ident || peek().type == Tok::String)
                    rc.alias = advance().text;
            }
            c.columns.push_back(std::move(rc));
        } while (opt(","));
        if (kw("FROM")) from(c.from);
        if (kw("WHERE")) c.where = expr();
        if (kw("GROUP")) {
            expectKw("BY");
            do c.groupBy.push_back(expr());
            while (opt(","));
        }
        if (kw("HAVING")) c.having = expr();
        return c;
    }

    void from(std::vector<FromItem>& items) {
        fromItems(items, JoinType::Inner, false);
        while (true) {
            JoinType jt = JoinType::Inner;
            bool natural = false;
            if (opt(",")) {
                jt = JoinType::Cross;
            } else {
                if (kw("NATURAL")) natural = true;
                if (kw("LEFT")) {
                    kw("OUTER");
                    jt = JoinType::Left;
                } else if (kw("INNER")) {
                    jt = JoinType::Inner;
                } else if (kw("CROSS")) {
                    jt = JoinType::Cross;
                } else if (!peekKw("JOIN")) {
                    if (natural) fail("expected JOIN");
                    break;
                }
                expectKw("JOIN");
            }
            const auto at = items.size();
            fromItems(items, jt, natural);
            FromItem& item = items[at];
            if (kw("ON")) {
                item.on = expr();
            } else if (kw("USING")) {
                expect("(");
                do item.usingCols.push_back(name());
                while (opt(","));
                expect(")");
            }
            if (item.join == JoinType::Cross && item.on) item.join = JoinType::Inner;
        }
    }

    // One FROM term; a parenthesised join list is flattened into the outer list (inner/cross joins only).
    void fromItems(std::vector<FromItem>& items, JoinType jt, bool natural) {
        if (peekOp("(") && !peekKw("SELECT", 1) && !peekKw("VALUES", 1)) {
            ++pos_;
            const auto at = items.size();
            from(items);
            expect(")");
            // Flattening keeps the meaning when the group comes first or contains only inner joins.
            for (std::size_t k = at + 1; k < items.size(); ++k)
                if (items[k].join == JoinType::Left && at != 0) fail("LEFT JOIN inside parentheses is only supported at the start of FROM");
            items[at].join = jt;
            items[at].natural = natural;
            if (kw("AS") || peek().type == Tok::Ident) fail("aliases for parenthesised joins are not supported");
            return;
        }
        FromItem item = fromItem();
        item.join = jt;
        item.natural = natural;
        items.push_back(std::move(item));
    }

    FromItem fromItem() {
        FromItem f;
        if (opt("(")) {
            f.subquery = select();
            expect(")");
        } else {
            f.table = name();
        }
        if (kw("AS"))
            f.alias = name();
        else if (peek().type == Tok::Ident && !(upper(peek().text) == "INDEXED"))
            f.alias = advance().text;
        // Index hints are accepted and ignored (the planner decides).
        if (peekKw("NOT") && peek(1).type == Tok::Ident && upper(peek(1).text) == "INDEXED") {
            pos_ += 2;
        } else if (identIs("INDEXED")) {
            expectKw("BY");
            name();
        }
        return f;
    }

    void insert(Statement& st) {
        st.kind = StmtKind::Insert;
        if (kw("REPLACE"))
            st.orReplace = true;
        else if (kw("OR")) {
            if (kw("REPLACE"))
                st.orReplace = true;
            else if (identIs("IGNORE"))
                st.orIgnore = true;
            else
                fail("expected REPLACE or IGNORE");
        }
        expectKw("INTO");
        st.table = name();
        if (opt("(")) {
            do st.columns.push_back(name());
            while (opt(","));
            expect(")");
        }
        if (kw("VALUES")) {
            do {
                expect("(");
                std::vector<ExprPtr> row;
                do row.push_back(expr());
                while (opt(","));
                expect(")");
                st.values.push_back(std::move(row));
            } while (opt(","));
        } else if (kw("DEFAULT")) {
            expectKw("VALUES");
            st.values.emplace_back();
        } else {
            st.select = select();
        }
    }

    void update(Statement& st) {
        st.kind = StmtKind::Update;
        if (kw("OR")) {
            if (kw("REPLACE"))
                st.orReplace = true;
            else if (identIs("IGNORE"))
                st.orIgnore = true;
        }
        st.table = name();
        expectKw("SET");
        do {
            auto col = name();
            expect("=");
            st.assignments.emplace_back(col, expr());
        } while (opt(","));
        if (kw("WHERE")) st.where = expr();
    }

    void skipParens() {
        int depth = 0;
        do {
            if (peek().type == Tok::End) fail("unbalanced parentheses");
            if (peekOp("(")) ++depth;
            if (peekOp(")")) --depth;
            ++pos_;
        } while (depth > 0);
    }

    std::string typeName() {
        std::string t;
        while (peek().type == Tok::Ident) {
            if (!t.empty()) t += " ";
            t += advance().text;
        }
        if (!t.empty() && peekOp("(")) {
            const auto start = pos_;
            skipParens();
            for (auto i = start; i < pos_; ++i) t += toks_[i].text;
        }
        return t;
    }

    void create(Statement& st) {
        if (identIs("TEMP") || identIs("TEMPORARY")) {
        }
        bool unique = kw("UNIQUE");
        if (kw("TABLE")) {
            st.kind = StmtKind::CreateTable;
            if (kw("IF")) {
                expectKw("NOT");
                expectKw("EXISTS");
                st.ifNotExists = true;
            }
            st.name = name();
            if (kw("AS")) {
                st.select = select();
                return;
            }
            expect("(");
            do {
                if (identIs("CONSTRAINT")) name();
                if (kw("PRIMARY")) {
                    expectKw("KEY");
                    expect("(");
                    do {
                        st.tablePrimaryKey.push_back(name());
                        kw("ASC") || kw("DESC");
                    } while (opt(","));
                    expect(")");
                    continue;
                }
                if (kw("UNIQUE")) {
                    expect("(");
                    std::vector<std::string> cols;
                    do cols.push_back(name());
                    while (opt(","));
                    expect(")");
                    st.tableUnique.push_back(std::move(cols));
                    continue;
                }
                if (identIs("CHECK") || identIs("FOREIGN")) {
                    while (!peekOp(",") && !peekOp(")")) {
                        if (peekOp("("))
                            skipParens();
                        else
                            advance();
                    }
                    continue;
                }
                ColumnDef col;
                col.name = name();
                col.type = typeName();
                while (!peekOp(",") && !peekOp(")")) {
                    if (kw("PRIMARY")) {
                        expectKw("KEY");
                        col.primaryKey = true;
                        kw("ASC") || kw("DESC");
                        if (identIs("AUTOINCREMENT")) col.autoincrement = true;
                    } else if (kw("NOT")) {
                        expectKw("NULL");
                        col.notNull = true;
                    } else if (kw("NULL")) {
                    } else if (kw("UNIQUE")) {
                        col.unique = true;
                    } else if (kw("DEFAULT")) {
                        if (opt("(")) {
                            col.defaultValue = expr();
                            expect(")");
                        } else {
                            col.defaultValue = unary();
                        }
                    } else if (kw("COLLATE")) {
                        advance();
                    } else if (identIs("CONSTRAINT")) {
                        name();
                    } else if (identIs("REFERENCES") || identIs("CHECK")) {
                        if (peek().type == Tok::Ident) advance();
                        if (peekOp("(")) skipParens();
                    } else {
                        fail("unsupported column constraint");
                    }
                }
                st.columnDefs.push_back(std::move(col));
            } while (opt(","));
            expect(")");
            if (identIs("WITHOUT")) name();
            return;
        }
        if (kw("INDEX")) {
            st.kind = StmtKind::CreateIndex;
            st.unique = unique;
            if (kw("IF")) {
                expectKw("NOT");
                expectKw("EXISTS");
                st.ifNotExists = true;
            }
            st.name = name();
            expectKw("ON");
            st.table = name();
            expect("(");
            do {
                st.columns.push_back(name());
                if (kw("COLLATE")) advance();
                kw("ASC") || kw("DESC");
            } while (opt(","));
            expect(")");
            if (kw("WHERE")) fail("partial indexes are not supported");
            return;
        }
        if (kw("VIEW")) {
            st.kind = StmtKind::CreateView;
            if (kw("IF")) {
                expectKw("NOT");
                expectKw("EXISTS");
                st.ifNotExists = true;
            }
            st.name = name();
            if (opt("(")) {
                do st.columns.push_back(name());
                while (opt(","));
                expect(")");
            }
            expectKw("AS");
            st.select = select();
            return;
        }
        fail("expected TABLE, INDEX or VIEW");
    }

    // ---- expressions (SQLite precedence) ----
    ExprPtr orExpr() {
        auto l = andExpr();
        while (kw("OR")) l = makeBinary("OR", l, andExpr());
        return l;
    }
    ExprPtr andExpr() {
        auto l = notExpr();
        while (kw("AND")) l = makeBinary("AND", l, notExpr());
        return l;
    }
    ExprPtr notExpr() {
        if (kw("NOT")) return makeUnary("NOT", notExpr());
        return equality();
    }
    ExprPtr equality() {
        auto l = comparison();
        while (true) {
            if (peekOp("=") || peekOp("==") || peekOp("!=") || peekOp("<>")) {
                std::string op = advance().text;
                if (op == "==") op = "=";
                if (op == "!=") op = "<>";
                l = makeBinary(op, l, comparison());
                continue;
            }
            if (kw("IS")) {
                const bool neg = kw("NOT");
                if (kw("NULL")) {
                    auto e = std::make_shared<Expr>();
                    e->kind = ExprKind::IsNull;
                    e->negated = neg;
                    e->args = {l};
                    l = e;
                } else {
                    l = makeBinary(neg ? "IS NOT" : "IS", l, comparison());
                }
                continue;
            }
            if (kw("ISNULL") || (peekKw("NOT") && peekKw("NULL", 1))) {
                if (peekKw("NOT")) pos_ += 2;
                auto e = std::make_shared<Expr>();
                e->kind = ExprKind::IsNull;
                e->args = {l};
                e->negated = toks_[pos_ - 1].text == "NULL";
                l = e;
                continue;
            }
            if (kw("NOTNULL")) {
                auto e = std::make_shared<Expr>();
                e->kind = ExprKind::IsNull;
                e->negated = true;
                e->args = {l};
                l = e;
                continue;
            }
            bool neg = false;
            if (peekKw("NOT") && (peekKw("IN", 1) || peekKw("LIKE", 1) || peekKw("GLOB", 1) || peekKw("BETWEEN", 1))) {
                ++pos_;
                neg = true;
            }
            if (kw("IN")) {
                auto e = std::make_shared<Expr>();
                e->negated = neg;
                if (peek().type == Tok::Ident) {
                    // "x IN tablename" is shorthand for "x IN (SELECT * FROM tablename)".
                    e->kind = ExprKind::InSelect;
                    e->args = {l};
                    auto sel = std::make_shared<Select>();
                    SelectCore c;
                    ResultColumn rc;
                    rc.star = true;
                    c.columns.push_back(rc);
                    FromItem f;
                    f.table = name();
                    c.from.push_back(f);
                    sel->cores.push_back(std::move(c));
                    e->select = sel;
                    l = e;
                    continue;
                }
                expect("(");
                if (peekKw("SELECT") || peekKw("VALUES")) {
                    e->kind = ExprKind::InSelect;
                    e->args = {l};
                    e->select = select();
                } else {
                    e->kind = ExprKind::InList;
                    e->args = {l};
                    if (!peekOp(")")) {
                        do e->args.push_back(expr());
                        while (opt(","));
                    }
                }
                expect(")");
                l = e;
                continue;
            }
            if (peekKw("LIKE") || peekKw("GLOB")) {
                const bool glob = advance().text == "GLOB";
                auto e = std::make_shared<Expr>();
                e->kind = ExprKind::Like;
                e->glob = glob;
                e->negated = neg;
                e->args = {l, comparison()};
                if (kw("ESCAPE")) e->args.push_back(comparison());
                l = e;
                continue;
            }
            if (kw("BETWEEN")) {
                auto e = std::make_shared<Expr>();
                e->kind = ExprKind::Between;
                e->negated = neg;
                auto lo = comparison();
                expectKw("AND");
                auto hi = comparison();
                e->args = {l, lo, hi};
                l = e;
                continue;
            }
            if (neg) fail("unexpected NOT");
            return l;
        }
    }
    ExprPtr comparison() {
        auto l = bitwise();
        while (peekOp("<") || peekOp("<=") || peekOp(">") || peekOp(">=")) {
            const std::string op = advance().text;
            l = makeBinary(op, l, bitwise());
        }
        return l;
    }
    ExprPtr bitwise() {
        auto l = additive();
        while (peekOp("&") || peekOp("|") || peekOp("<<") || peekOp(">>")) {
            const std::string op = advance().text;
            l = makeBinary(op, l, additive());
        }
        return l;
    }
    ExprPtr additive() {
        auto l = multiplicative();
        while (peekOp("+") || peekOp("-")) {
            const std::string op = advance().text;
            l = makeBinary(op, l, multiplicative());
        }
        return l;
    }
    ExprPtr multiplicative() {
        auto l = concat();
        while (peekOp("*") || peekOp("/") || peekOp("%")) {
            const std::string op = advance().text;
            l = makeBinary(op, l, concat());
        }
        return l;
    }
    ExprPtr concat() {
        auto l = unary();
        while (opt("||")) l = makeBinary("||", l, unary());
        return l;
    }
    ExprPtr unary() {
        if (peekOp("-") || peekOp("+") || peekOp("~")) {
            const std::string op = advance().text;
            auto inner = unary();
            if (op == "-" && inner->kind == ExprKind::Literal && inner->name == "int64-min-magnitude")
                return makeLiteral(Value::integer(INT64_MIN));
            if (op == "-" && inner->kind == ExprKind::Literal && inner->value.isNumeric() && !negLiteralGuard_) {
                // Fold "-5" into a literal (keeps INT64_MIN representable).
                return makeLiteral(negate(inner->value));
            }
            return makeUnary(op, inner);
        }
        auto e = primary();
        while (kw("COLLATE")) advance();
        return e;
    }

    ExprPtr primary() {
        const Token& t = peek();
        if (t.type == Tok::Number) {
            advance();
            if (t.text.size() > 2 && (t.text[1] == 'x' || t.text[1] == 'X')) {
                return makeLiteral(Value::integer(static_cast<std::int64_t>(std::strtoull(t.text.c_str() + 2, nullptr, 16))));
            }
            if (t.text.find_first_of(".eE") == std::string::npos) {
                errno = 0;
                const long long v = std::strtoll(t.text.c_str(), nullptr, 10);
                if (errno != ERANGE) return makeLiteral(Value::integer(v));
                if (t.text == "9223372036854775808") {
                    // Only representable as -9223372036854775808; a REAL otherwise (like SQLite).
                    auto e = makeLiteral(Value::real(9223372036854775808.0));
                    e->name = "int64-min-magnitude";
                    return e;
                }
            }
            return makeLiteral(Value::real(std::strtod(t.text.c_str(), nullptr)));
        }
        if (t.type == Tok::String) {
            advance();
            return makeLiteral(Value::text(t.text));
        }
        if (t.type == Tok::Blob) {
            advance();
            std::vector<std::uint8_t> b;
            for (std::size_t i = 0; i + 1 < t.text.size(); i += 2)
                b.push_back(static_cast<std::uint8_t>(std::stoi(t.text.substr(i, 2), nullptr, 16)));
            return makeLiteral(Value::blob(std::move(b)));
        }
        if (kw("NULL")) return makeLiteral(Value::null());
        if (opt("(")) {
            if (peekKw("SELECT") || peekKw("VALUES")) {
                auto e = std::make_shared<Expr>();
                e->kind = ExprKind::Subquery;
                e->select = select();
                expect(")");
                return e;
            }
            auto e = expr();
            expect(")");
            return e;
        }
        if (kw("CASE")) {
            auto e = std::make_shared<Expr>();
            e->kind = ExprKind::Case;
            if (!peekKw("WHEN")) {
                e->hasBase = true;
                e->args.push_back(expr());
            }
            while (kw("WHEN")) {
                e->args.push_back(expr());
                expectKw("THEN");
                e->args.push_back(expr());
            }
            if (kw("ELSE")) {
                e->hasElse = true;
                e->args.push_back(expr());
            }
            expectKw("END");
            return e;
        }
        if (kw("CAST")) {
            expect("(");
            auto e = std::make_shared<Expr>();
            e->kind = ExprKind::Cast;
            e->args = {expr()};
            expectKw("AS");
            e->name = typeName();
            if (e->name.empty()) fail("expected a type name");
            expect(")");
            return e;
        }
        if (kw("EXISTS")) {
            expect("(");
            auto e = std::make_shared<Expr>();
            e->kind = ExprKind::Exists;
            e->select = select();
            expect(")");
            return e;
        }
        if (t.type == Tok::Keyword && (t.text == "REPLACE" || t.text == "LIKE" || t.text == "GLOB") && peekOp("(", 1)) {
            // Functions whose names are keywords.
            advance();
            return call(lowerCopy(t.text));
        }
        if (t.type == Tok::Ident) {
            advance();
            if (upper(t.text) == "TRUE") return makeLiteral(Value::integer(1));
            if (upper(t.text) == "FALSE") return makeLiteral(Value::integer(0));
            if (peekOp("(")) return call(lowerCopy(t.text));
            if (opt(".")) {
                const auto col = name();
                return makeColumn(t.text, col);
            }
            return makeColumn("", t.text);
        }
        fail("expected an expression");
    }

    ExprPtr call(std::string fname) {
        expect("(");
        auto e = std::make_shared<Expr>();
        e->kind = ExprKind::Function;
        e->name = std::move(fname);
        if (opt("*")) {
            e->star = true;
        } else if (!peekOp(")")) {
            if (kw("DISTINCT"))
                e->distinct = true;
            else
                kw("ALL");
            do e->args.push_back(expr());
            while (opt(","));
        }
        expect(")");
        return e;
    }

    std::string_view sql_;
    std::vector<Token> toks_;
    std::size_t pos_ = 0;
    bool negLiteralGuard_ = false;
};

}  // namespace

Statement parseStatement(std::string_view sql) {
    Parser p(sql);
    return p.statement();
}

SelectPtr parseSelect(std::string_view sql) {
    Parser p(sql);
    auto s = p.select();
    if (!p.atEnd()) throw SqlError("unexpected text after SELECT");
    return s;
}

ExprPtr parseExpression(std::string_view sql) {
    Parser p(sql);
    auto e = p.expr();
    if (!p.atEnd()) throw SqlError("unexpected text after expression");
    return e;
}

}  // namespace tq
