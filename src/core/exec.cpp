#include "exec.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <random>
#include <sstream>

namespace tq {

void ExecCtx::check() const {
    if (interrupt != nullptr && interrupt->load(std::memory_order_relaxed)) throw ExecError("interrupted");
}

std::string PlanNode::text(bool analyze, int indent) const {
    std::ostringstream s;
    s << std::string(static_cast<std::size_t>(indent) * 2, ' ') << (indent > 0 ? "└─ " : "") << op;
    if (!detail.empty()) s << " " << detail;
    s << "  (est " << std::fixed << std::setprecision(0) << estRows << " rows, cost " << estCost << ")";
    if (analyze) s << " [actual " << rows << " rows, " << loops << " loops, " << std::setprecision(2) << ms << " ms]";
    s << "\n";
    for (const auto& c : children) s << c.text(analyze, indent + 1);
    return s.str();
}

void Op::open(ExecCtx& ctx, const Row* params) {
    ++loops;
    if (!ctx.analyze) {
        doOpen(ctx, params);
        return;
    }
    const auto t0 = std::chrono::steady_clock::now();
    doOpen(ctx, params);
    ns += static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
}

bool Op::next(ExecCtx& ctx, Row& out) {
    if (!ctx.analyze) {
        const bool ok = doNext(ctx, out);
        if (ok) ++rows;
        return ok;
    }
    const auto t0 = std::chrono::steady_clock::now();
    const bool ok = doNext(ctx, out);
    ns += static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
    if (ok) ++rows;
    return ok;
}

PlanNode Op::describe() const {
    PlanNode n;
    n.op = name;
    n.detail = detail;
    n.estRows = estRows;
    n.estCost = estCost;
    n.rows = rows;
    n.loops = loops;
    n.ms = ns / 1e6;
    for (const auto& k : kids) n.children.push_back(k->describe());
    return n;
}

// ---- expression evaluation -------------------------------------------------------------------

namespace {

bool numericAffinity(int a) {
    return a == static_cast<int>(Affinity::Integer) || a == static_cast<int>(Affinity::Real) || a == static_cast<int>(Affinity::Numeric);
}

// SQLite comparison affinity rules.
void applyCompareAffinity(int la, Value& l, int ra, Value& r) {
    if (numericAffinity(la) && !numericAffinity(ra)) {
        if (r.type() == Type::Text) r = applyAffinity(r, Affinity::Numeric);
    } else if (numericAffinity(ra) && !numericAffinity(la)) {
        if (l.type() == Type::Text) l = applyAffinity(l, Affinity::Numeric);
    } else if (la == static_cast<int>(Affinity::Text) && ra < 0) {
        if (r.isNumeric()) r = Value::text(r.asText());
    } else if (ra == static_cast<int>(Affinity::Text) && la < 0) {
        if (l.isNumeric()) l = Value::text(l.asText());
    }
}

int affinityOfExpr(const Expr& e) {
    return e.affinity;
}

Value compareExprs(const Expr& a, const Expr& b, const Row& row, ExecCtx& ctx, std::string_view op) {
    Value l = eval(a, row, ctx);
    Value r = eval(b, row, ctx);
    applyCompareAffinity(affinityOfExpr(a), l, affinityOfExpr(b), r);
    return compareOp(l, r, op);
}

Value three(int t) {
    return t < 0 ? Value::null() : Value::boolean(t != 0);
}

std::size_t utf8Length(std::string_view s) {
    std::size_t n = 0;
    for (unsigned char c : s)
        if ((c & 0xC0) != 0x80) ++n;
    return n;
}

// Byte offset of the k-th code point (k may equal the length).
std::size_t utf8Offset(std::string_view s, std::size_t k) {
    std::size_t i = 0;
    std::size_t n = 0;
    while (i < s.size()) {
        if ((static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) {
            if (n == k) return i;
            ++n;
        }
        ++i;
    }
    return s.size();
}

Value substrImpl(const Value& x, std::int64_t start, bool hasLen, std::int64_t len) {
    if (x.type() == Type::Blob) {
        const auto& b = x.blobRef().bytes;
        const auto n = static_cast<std::int64_t>(b.size());
        std::int64_t s = start > 0 ? start - 1 : (start < 0 ? n + start : -1);
        std::int64_t l = hasLen ? len : n;
        if (start == 0 && hasLen) l -= 1;
        if (hasLen && len < 0) {
            s += len;
            l = -len;
        }
        if (s < 0) {
            l += s;
            s = 0;
        }
        if (l <= 0 || s >= n) return Value::blob({});
        l = std::min(l, n - s);
        return Value::blob(Bytes(b.begin() + s, b.begin() + s + l));
    }
    const std::string t = x.asText();
    const auto n = static_cast<std::int64_t>(utf8Length(t));
    std::int64_t s = 0;
    std::int64_t l = hasLen ? len : n + 1;
    if (start > 0) {
        s = start - 1;
    } else if (start < 0) {
        s = n + start;
        if (s < 0) {
            l += s;
            s = 0;
        }
    } else {
        s = 0;
        if (hasLen) l -= 1;
    }
    if (hasLen && len < 0) {
        const std::int64_t end = s;
        s = std::max<std::int64_t>(0, s + len);
        l = end - s;
    }
    if (l <= 0 || s >= n) return Value::text("");
    const auto e = std::min(n, s + l);
    const auto b0 = utf8Offset(t, static_cast<std::size_t>(s));
    const auto b1 = utf8Offset(t, static_cast<std::size_t>(e));
    return Value::text(t.substr(b0, b1 - b0));
}

std::string asciiCase(std::string s, bool up) {
    for (auto& c : s) {
        if (up && c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
        if (!up && c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    }
    return s;
}

Value roundImpl(const Value& x, std::int64_t digits) {
    if (x.isNull()) return {};
    const double v = x.asReal();
    digits = std::clamp<std::int64_t>(digits, 0, 30);
    if (digits == 0) return Value::real(v < 0 ? -std::floor(-v + 0.5) : std::floor(v + 0.5));
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*f", static_cast<int>(digits), v);
    return Value::real(std::strtod(buf, nullptr));
}

Value scalarFunction(const Expr& e, const Row& row, ExecCtx& ctx) {
    const auto& f = e.name;
    std::vector<Value> a;
    a.reserve(e.args.size());
    // Lazy evaluation for coalesce/ifnull/iif.
    if (f == "coalesce" || f == "ifnull") {
        if (e.args.size() < 2) throw ExecError("wrong number of arguments to function " + f + "()");
        for (const auto& x : e.args) {
            auto v = eval(*x, row, ctx);
            if (!v.isNull()) return v;
        }
        return {};
    }
    if (f == "iif") {
        if (e.args.size() != 3) throw ExecError("wrong number of arguments to function iif()");
        return eval(*e.args[0], row, ctx).truth() == 1 ? eval(*e.args[1], row, ctx) : eval(*e.args[2], row, ctx);
    }
    for (const auto& x : e.args) a.push_back(eval(*x, row, ctx));
    auto need = [&](std::size_t lo, std::size_t hi) {
        if (a.size() < lo || a.size() > hi) throw ExecError("wrong number of arguments to function " + f + "()");
    };
    if (f == "abs") {
        need(1, 1);
        const auto v = toNumeric(a[0]);
        if (v.isNull()) return {};
        if (v.type() == Type::Integer) {
            if (v.intRef() == INT64_MIN) throw ExecError("integer overflow");
            return Value::integer(std::llabs(v.intRef()));
        }
        return Value::real(std::fabs(v.asReal()));
    }
    if (f == "nullif") {
        need(2, 2);
        return Value::compare(a[0], a[1]) == 0 && !a[0].isNull() ? Value::null() : a[0];
    }
    if (f == "length") {
        need(1, 1);
        if (a[0].isNull()) return {};
        if (a[0].type() == Type::Blob) return Value::integer(static_cast<std::int64_t>(a[0].blobRef().bytes.size()));
        return Value::integer(static_cast<std::int64_t>(utf8Length(a[0].asText())));
    }
    if (f == "lower" || f == "upper") {
        need(1, 1);
        if (a[0].isNull()) return {};
        return Value::text(asciiCase(a[0].asText(), f == "upper"));
    }
    if (f == "substr" || f == "substring") {
        need(2, 3);
        if (a[0].isNull() || a[1].isNull() || (a.size() == 3 && a[2].isNull())) return {};
        return substrImpl(a[0], a[1].asInt(), a.size() == 3, a.size() == 3 ? a[2].asInt() : 0);
    }
    if (f == "trim" || f == "ltrim" || f == "rtrim") {
        need(1, 2);
        if (a[0].isNull() || (a.size() == 2 && a[1].isNull())) return {};
        const std::string chars = a.size() == 2 ? a[1].asText() : " ";
        std::string s = a[0].asText();
        if (f != "rtrim") {
            const auto p = s.find_first_not_of(chars);
            s = p == std::string::npos ? std::string() : s.substr(p);
        }
        if (f != "ltrim") {
            const auto p = s.find_last_not_of(chars);
            s = p == std::string::npos ? std::string() : s.substr(0, p + 1);
        }
        return Value::text(s);
    }
    if (f == "round") {
        need(1, 2);
        if (a[0].isNull() || (a.size() == 2 && a[1].isNull())) return {};
        return roundImpl(a[0], a.size() == 2 ? a[1].asInt() : 0);
    }
    if (f == "typeof") {
        need(1, 1);
        return Value::text(a[0].typeName());
    }
    if (f == "instr") {
        need(2, 2);
        if (a[0].isNull() || a[1].isNull()) return {};
        const auto h = a[0].asText();
        const auto pos = h.find(a[1].asText());
        return Value::integer(pos == std::string::npos ? 0 : static_cast<std::int64_t>(utf8Length(h.substr(0, pos))) + 1);
    }
    if (f == "replace") {
        need(3, 3);
        if (a[0].isNull() || a[1].isNull() || a[2].isNull()) return {};
        std::string s = a[0].asText();
        const std::string from = a[1].asText();
        const std::string to = a[2].asText();
        if (from.empty()) return Value::text(s);
        std::string out;
        std::size_t i = 0;
        while (true) {
            const auto p = s.find(from, i);
            if (p == std::string::npos) break;
            out += s.substr(i, p - i) + to;
            i = p + from.size();
        }
        out += s.substr(i);
        return Value::text(out);
    }
    if (f == "hex") {
        need(1, 1);
        static const char* digits = "0123456789ABCDEF";
        std::string src = a[0].type() == Type::Blob ? std::string(a[0].blobRef().bytes.begin(), a[0].blobRef().bytes.end()) : a[0].asText();
        std::string out;
        for (unsigned char c : src) {
            out += digits[c >> 4];
            out += digits[c & 15];
        }
        return Value::text(out);
    }
    if (f == "random") {
        static std::mt19937_64 rng(42);
        return Value::integer(static_cast<std::int64_t>(rng()));
    }
    if (f == "min" || f == "max") {
        if (a.size() < 2) throw ExecError("misuse of aggregate function " + f + "()");
        Value best;
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (a[i].isNull()) return {};
            if (i == 0 || (f == "min" ? Value::compare(a[i], best) < 0 : Value::compare(a[i], best) > 0)) best = a[i];
        }
        return best;
    }
    if (f == "likely" || f == "unlikely" || f == "likelihood") {
        need(1, 2);
        return a[0];
    }
    if (f == "sqlite_version" || f == "tinyquery_version") return Value::text("0.1.0");
    if (isAggregateName(f, a.size())) throw ExecError("misuse of aggregate function " + f + "()");
    throw ExecError("no such function: " + f);
}

void runSubquery(SubPlan& sp, const Row& row, ExecCtx& ctx, bool wantSet, int lhsAffinity) {
    ctx.outer.push_back(&row);
    struct Pop {
        ExecCtx& c;
        ~Pop() { c.outer.pop_back(); }
    } pop{ctx};
    sp.root->open(ctx);
    Row r;
    sp.exists = false;
    sp.scalar = Value::null();
    sp.set.clear();
    sp.setHasNull = false;
    bool first = true;
    while (sp.root->next(ctx, r)) {
        sp.exists = true;
        if (first) {
            sp.scalar = r.empty() ? Value::null() : r[0];
            first = false;
            if (!wantSet) break;
        }
        if (wantSet) {
            Value v = r.empty() ? Value::null() : r[0];
            if (v.isNull()) {
                sp.setHasNull = true;
                continue;
            }
            if (numericAffinity(lhsAffinity) && v.type() == Type::Text) v = applyAffinity(v, Affinity::Numeric);
            if (lhsAffinity == static_cast<int>(Affinity::Text) && v.isNumeric()) v = Value::text(v.asText());
            sp.set.insert(std::move(v));
        }
    }
    sp.root->close();
    sp.cached = !sp.correlated;
}

}  // namespace

bool isAggregateName(std::string_view name, std::size_t argc) {
    if (name == "count" || name == "sum" || name == "total" || name == "avg" || name == "group_concat") return true;
    if ((name == "min" || name == "max") && argc <= 1) return true;
    return false;
}

bool likeMatch(std::string_view p, std::string_view s, bool glob, int escape) {
    std::size_t pi = 0;
    std::size_t si = 0;
    std::size_t starP = std::string_view::npos;
    std::size_t starS = 0;
    auto lowerc = [](char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; };
    const char any = glob ? '*' : '%';
    const char one = glob ? '?' : '_';
    while (si < s.size()) {
        if (pi < p.size()) {
            const char pc = p[pi];
            if (!glob && escape >= 0 && pc == static_cast<char>(escape) && pi + 1 < p.size()) {
                if (p[pi + 1] == s[si]) {
                    pi += 2;
                    ++si;
                    continue;
                }
            } else if (pc == any) {
                starP = pi++;
                starS = si;
                continue;
            } else if (pc == one) {
                ++pi;
                ++si;
                while (si < s.size() && (static_cast<unsigned char>(s[si]) & 0xC0) == 0x80) ++si;
                continue;
            } else if (glob && pc == '[') {
                std::size_t j = pi + 1;
                bool neg = false;
                if (j < p.size() && p[j] == '^') {
                    neg = true;
                    ++j;
                }
                bool hit = false;
                bool firstChar = true;
                while (j < p.size() && (p[j] != ']' || firstChar)) {
                    if (j + 2 < p.size() && p[j + 1] == '-' && p[j + 2] != ']') {
                        if (s[si] >= p[j] && s[si] <= p[j + 2]) hit = true;
                        j += 3;
                    } else {
                        if (s[si] == p[j]) hit = true;
                        ++j;
                    }
                    firstChar = false;
                }
                if (j < p.size() && hit != neg) {
                    pi = j + 1;
                    ++si;
                    continue;
                }
            } else if (glob ? pc == s[si] : lowerc(pc) == lowerc(s[si])) {
                ++pi;
                ++si;
                continue;
            }
        }
        if (starP != std::string_view::npos) {
            pi = starP + 1;
            si = ++starS;
            continue;
        }
        return false;
    }
    while (pi < p.size() && p[pi] == any) ++pi;
    return pi == p.size();
}

Value castTo(const Value& v, const std::string& type) {
    if (v.isNull()) return v;
    const auto aff = affinityOf(type);
    switch (aff) {
        case Affinity::Integer: return Value::integer(v.asInt());
        case Affinity::Real: return Value::real(v.asReal());
        case Affinity::Text: return Value::text(v.asText());
        case Affinity::Blob: {
            if (v.type() == Type::Blob) return v;
            const auto t = v.asText();
            return Value::blob(Bytes(t.begin(), t.end()));
        }
        case Affinity::Numeric: {
            Value n = toNumeric(v);
            if (n.type() == Type::Real) {
                const double d = n.realRef();
                if (std::isfinite(d) && d == std::floor(d) && std::fabs(d) < 9.0e15) return Value::integer(static_cast<std::int64_t>(d));
            }
            return n;
        }
    }
    return v;
}

Value eval(const Expr& e, const Row& row, ExecCtx& ctx) {
    switch (e.kind) {
        case ExprKind::Literal: return e.value;
        case ExprKind::Slot: {
            if (e.depth == 0) return row[static_cast<std::size_t>(e.slot)];
            const auto idx = ctx.outer.size() - static_cast<std::size_t>(e.depth);
            return (*ctx.outer[idx])[static_cast<std::size_t>(e.slot)];
        }
        case ExprKind::Unary: {
            Value v = eval(*e.args[0], row, ctx);
            if (e.name == "-") return negate(v);
            if (e.name == "+") return v;
            if (e.name == "~") return v.isNull() ? v : Value::integer(~toNumeric(v).asInt());
            const int t = v.truth();
            return t < 0 ? Value::null() : Value::boolean(t == 0);
        }
        case ExprKind::Binary: {
            const auto& op = e.name;
            if (op == "AND") {
                const int l = eval(*e.args[0], row, ctx).truth();
                if (l == 0) return Value::boolean(false);
                const int r = eval(*e.args[1], row, ctx).truth();
                if (r == 0) return Value::boolean(false);
                return (l == 1 && r == 1) ? Value::boolean(true) : Value::null();
            }
            if (op == "OR") {
                const int l = eval(*e.args[0], row, ctx).truth();
                if (l == 1) return Value::boolean(true);
                const int r = eval(*e.args[1], row, ctx).truth();
                if (r == 1) return Value::boolean(true);
                return (l == 0 && r == 0) ? Value::boolean(false) : Value::null();
            }
            if (op == "=" || op == "<>" || op == "<" || op == "<=" || op == ">" || op == ">=")
                return compareExprs(*e.args[0], *e.args[1], row, ctx, op);
            if (op == "IS" || op == "IS NOT") {
                Value l = eval(*e.args[0], row, ctx);
                Value r = eval(*e.args[1], row, ctx);
                applyCompareAffinity(e.args[0]->affinity, l, e.args[1]->affinity, r);
                bool same = false;
                if (l.isNull() || r.isNull())
                    same = l.isNull() && r.isNull();
                else
                    same = Value::compare(l, r) == 0;
                return Value::boolean(op == "IS" ? same : !same);
            }
            const Value l = eval(*e.args[0], row, ctx);
            const Value r = eval(*e.args[1], row, ctx);
            if (op == "+") return add(l, r);
            if (op == "-") return subtract(l, r);
            if (op == "*") return multiply(l, r);
            if (op == "/") return divide(l, r);
            if (op == "%") return modulo(l, r);
            if (op == "||") {
                if (l.isNull() || r.isNull()) return {};
                return Value::text(l.asText() + r.asText());
            }
            if (l.isNull() || r.isNull()) return {};
            const auto x = toNumeric(l).asInt();
            const auto y = toNumeric(r).asInt();
            if (op == "&") return Value::integer(x & y);
            if (op == "|") return Value::integer(x | y);
            if (op == "<<" || op == ">>") {
                std::int64_t shift = op == "<<" ? y : -y;
                if (shift >= 64) return Value::integer(0);
                if (shift <= -64) return Value::integer(x < 0 ? -1 : 0);
                if (shift >= 0) return Value::integer(static_cast<std::int64_t>(static_cast<std::uint64_t>(x) << shift));
                return Value::integer(x >> (-shift));
            }
            throw ExecError("unknown operator " + op);
        }
        case ExprKind::Between: {
            const Value ge = compareExprs(*e.args[0], *e.args[1], row, ctx, ">=");
            const Value le = compareExprs(*e.args[0], *e.args[2], row, ctx, "<=");
            const int a = ge.truth();
            const int b = le.truth();
            int t = 0;
            if (a == 0 || b == 0)
                t = 0;
            else if (a == 1 && b == 1)
                t = 1;
            else
                t = -1;
            if (e.negated && t >= 0) t = 1 - t;
            return three(t);
        }
        case ExprKind::InList: {
            Value l = eval(*e.args[0], row, ctx);
            if (e.args.size() == 1) return Value::boolean(e.negated);
            if (l.isNull()) return {};
            bool sawNull = false;
            for (std::size_t i = 1; i < e.args.size(); ++i) {
                Value lv = l;
                Value r = eval(*e.args[i], row, ctx);
                if (r.isNull()) {
                    sawNull = true;
                    continue;
                }
                applyCompareAffinity(e.args[0]->affinity, lv, e.args[i]->affinity, r);
                if (Value::compare(lv, r) == 0) return Value::boolean(!e.negated);
            }
            if (sawNull) return {};
            return Value::boolean(e.negated);
        }
        case ExprKind::InSelect: {
            auto& sp = *e.sub;
            Value l = eval(*e.args[0], row, ctx);
            if (!sp.cached || sp.correlated) runSubquery(sp, row, ctx, true, e.args[0]->affinity);
            if (!sp.exists) return Value::boolean(e.negated);
            if (l.isNull()) return {};
            if (sp.set.count(l) != 0) return Value::boolean(!e.negated);
            if (sp.setHasNull) return {};
            return Value::boolean(e.negated);
        }
        case ExprKind::Exists: {
            auto& sp = *e.sub;
            if (!sp.cached || sp.correlated) runSubquery(sp, row, ctx, false, -1);
            return Value::boolean(sp.exists != e.negated);
        }
        case ExprKind::Subquery: {
            auto& sp = *e.sub;
            if (!sp.cached || sp.correlated) runSubquery(sp, row, ctx, false, -1);
            return sp.scalar;
        }
        case ExprKind::Function: return scalarFunction(e, row, ctx);
        case ExprKind::Case: {
            std::size_t i = 0;
            Value base;
            if (e.hasBase) base = eval(*e.args[i++], row, ctx);
            const std::size_t end = e.args.size() - (e.hasElse ? 1 : 0);
            for (; i + 1 < end; i += 2) {
                if (e.hasBase) {
                    Value b = base;
                    Value w = eval(*e.args[i], row, ctx);
                    applyCompareAffinity(e.args[0]->affinity, b, e.args[i]->affinity, w);
                    if (!b.isNull() && !w.isNull() && Value::compare(b, w) == 0) return eval(*e.args[i + 1], row, ctx);
                } else if (eval(*e.args[i], row, ctx).truth() == 1) {
                    return eval(*e.args[i + 1], row, ctx);
                }
            }
            if (e.hasElse) return eval(*e.args.back(), row, ctx);
            return {};
        }
        case ExprKind::Cast: return castTo(eval(*e.args[0], row, ctx), e.name);
        case ExprKind::IsNull: {
            const bool n = eval(*e.args[0], row, ctx).isNull();
            return Value::boolean(e.negated ? !n : n);
        }
        case ExprKind::Like: {
            const Value v = eval(*e.args[0], row, ctx);
            const Value p = eval(*e.args[1], row, ctx);
            if (v.isNull() || p.isNull()) return {};
            int esc = -1;
            if (e.args.size() > 2) {
                const auto ev = eval(*e.args[2], row, ctx).asText();
                if (ev.size() != 1) throw ExecError("ESCAPE expression must be a single character");
                esc = static_cast<unsigned char>(ev[0]);
            }
            const bool m = likeMatch(p.asText(), v.asText(), e.glob, esc);
            return Value::boolean(e.negated ? !m : m);
        }
        case ExprKind::Column: throw ExecError("internal error: unresolved column " + e.toString());
        case ExprKind::AggRef: throw ExecError("internal error: aggregate outside of aggregation");
    }
    return {};
}

bool isTrue(const Expr& e, const Row& row, ExecCtx& ctx) {
    return eval(e, row, ctx).truth() == 1;
}

// ---- scans ------------------------------------------------------------------------------------

TableScan::TableScan(std::shared_ptr<TableInfo> t, int offset, int w) : table_(std::move(t)), offset_(offset) {
    width = w;
    name = "SCAN";
    detail = table_->name;
}

void TableScan::doOpen(ExecCtx& ctx, const Row* params) {
    static const Row empty;
    const Row& p = params != nullptr ? *params : empty;
    cursor_ = std::make_unique<Cursor>(*ctx.txn, table_->root, TreeKind::Table);
    done_ = false;
    single_ = false;
    hasHi_ = false;
    if (rowidEq) {
        Value v = applyAffinity(eval(*rowidEq, p, ctx), Affinity::Integer);
        if (v.type() != Type::Integer) {
            done_ = true;
            return;
        }
        single_ = true;
        hiValue_ = v.intRef();
        cursor_->seekRowid(v.intRef());
        return;
    }
    if (hi.expr) {
        Value v = applyAffinity(eval(*hi.expr, p, ctx), Affinity::Integer);
        if (v.isNull()) {
            done_ = true;
            return;
        }
        if (v.isNumeric()) {
            hasHi_ = true;
            const double d = v.asReal();
            if (v.type() == Type::Real && d != std::floor(d)) {
                hiValue_ = static_cast<std::int64_t>(std::floor(d));
                hiInclusive_ = true;
            } else {
                hiValue_ = v.asInt();
                hiInclusive_ = hi.inclusive;
            }
            if (d >= 9.2e18) hasHi_ = false;
            if (d < -9.2e18) done_ = true;
        }
        // text/blob upper bound: every integer rowid is smaller, no limit
    }
    if (lo.expr) {
        Value v = applyAffinity(eval(*lo.expr, p, ctx), Affinity::Integer);
        if (v.isNull() || v.type() == Type::Text || v.type() == Type::Blob) {
            done_ = true;
            return;
        }
        const double d = v.asReal();
        std::int64_t start = 0;
        if (d < -9.2e18) {
            cursor_->first();
            return;
        }
        if (d >= 9.2e18) {
            done_ = true;
            return;
        }
        if (v.type() == Type::Real && d != std::floor(d))
            start = static_cast<std::int64_t>(std::ceil(d));
        else
            start = v.asInt() + (lo.inclusive ? 0 : 1);
        cursor_->seekRowid(start);
        return;
    }
    cursor_->first();
}

bool TableScan::doNext(ExecCtx& ctx, Row& out) {
    if (done_ || !cursor_->valid()) return false;
    const auto rowid = cursor_->rowid();
    if (single_ && rowid != hiValue_) {
        done_ = true;
        return false;
    }
    if (hasHi_ && (rowid > hiValue_ || (!hiInclusive_ && rowid == hiValue_))) {
        done_ = true;
        return false;
    }
    if ((++ctx.rowsRead & 1023U) == 0) ctx.check();
    const auto rec = decodeRecord(cursor_->payload());
    const auto n = table_->columns.size();
    if (out.size() != static_cast<std::size_t>(width)) out.resize(static_cast<std::size_t>(width));
    for (std::size_t i = 0; i < n; ++i) out[static_cast<std::size_t>(offset_) + i] = i < rec.size() ? rec[i] : Value::null();
    if (table_->rowidAlias >= 0)
        out[static_cast<std::size_t>(offset_) + static_cast<std::size_t>(table_->rowidAlias)] = Value::integer(rowid);
    out[static_cast<std::size_t>(offset_) + n] = Value::integer(rowid);
    if (single_)
        done_ = true;
    else
        cursor_->next();
    return true;
}

IndexScan::IndexScan(std::shared_ptr<TableInfo> t, std::shared_ptr<IndexInfo> ix, int offset, int w)
    : table_(std::move(t)), index_(std::move(ix)), offset_(offset) {
    width = w;
    name = "SEARCH";
}

void IndexScan::doOpen(ExecCtx& ctx, const Row* params) {
    static const Row empty;
    const Row& p = params != nullptr ? *params : empty;
    cursor_ = std::make_unique<Cursor>(*ctx.txn, index_->root, TreeKind::Index);
    done_ = false;
    hasHi_ = hasLo_ = false;
    prefix_.clear();
    auto colAffinity = [this](std::size_t k) {
        const int c = index_->columns[k];
        return table_->columns[static_cast<std::size_t>(c)].affinity;
    };
    for (std::size_t i = 0; i < eq.size(); ++i) {
        Value v = eval(*eq[i], p, ctx);
        if (v.isNull()) {
            done_ = true;
            return;
        }
        Value probe = v;
        Value dummy;
        applyCompareAffinity(static_cast<int>(colAffinity(i)), dummy, eq[i]->affinity, probe);
        prefix_.push_back(probe);
    }
    const auto k = eq.size();
    if (hi.expr) {
        Value v = eval(*hi.expr, p, ctx);
        if (v.isNull()) {
            done_ = true;
            return;
        }
        Value dummy;
        applyCompareAffinity(static_cast<int>(colAffinity(k)), dummy, hi.expr->affinity, v);
        hiValue_ = v;
        hasHi_ = true;
    }
    Row key = prefix_;
    bool after = false;
    if (lo.expr) {
        Value v = eval(*lo.expr, p, ctx);
        if (v.isNull()) {
            done_ = true;
            return;
        }
        Value dummy;
        applyCompareAffinity(static_cast<int>(colAffinity(k)), dummy, lo.expr->affinity, v);
        key.push_back(v);
        after = !lo.inclusive;
        hasLo_ = true;
    }
    if (key.empty())
        cursor_->first();
    else
        cursor_->seekKey(encodeRecord(key), after);
}

bool IndexScan::doNext(ExecCtx& ctx, Row& out) {
    while (!done_ && cursor_->valid()) {
        const auto key = decodeRecord(cursor_->key());
        for (std::size_t i = 0; i < prefix_.size(); ++i) {
            if (Value::compare(key[i], prefix_[i]) != 0) {
                done_ = true;
                return false;
            }
        }
        const auto k = prefix_.size();
        if (hasHi_) {
            const int c = Value::compare(key[k], hiValue_);
            if (c > 0 || (c == 0 && !hi.inclusive)) {
                done_ = true;
                return false;
            }
        }
        cursor_->next();
        if ((hasHi_ || hasLo_) && key[k].isNull()) continue;  // NULL never satisfies a range
        if ((++ctx.rowsRead & 1023U) == 0) ctx.check();
        const auto rowid = key.back().asInt();
        Cursor t(*ctx.txn, table_->root, TreeKind::Table);
        t.seekRowid(rowid);
        if (!t.valid() || t.rowid() != rowid) throw ExecError("index " + index_->name + " points at a missing row");
        const auto rec = decodeRecord(t.payload());
        const auto n = table_->columns.size();
        if (out.size() != static_cast<std::size_t>(width)) out.resize(static_cast<std::size_t>(width));
        for (std::size_t i = 0; i < n; ++i) out[static_cast<std::size_t>(offset_) + i] = i < rec.size() ? rec[i] : Value::null();
        if (table_->rowidAlias >= 0)
            out[static_cast<std::size_t>(offset_) + static_cast<std::size_t>(table_->rowidAlias)] = Value::integer(rowid);
        out[static_cast<std::size_t>(offset_) + n] = Value::integer(rowid);
        return true;
    }
    return false;
}

SubqueryScan::SubqueryScan(OpPtr child, int offset, int w) : offset_(offset) {
    width = w;
    name = "SUBQUERY";
    kids.push_back(std::move(child));
}

void SubqueryScan::doOpen(ExecCtx& ctx, const Row*) {
    rows_.clear();
    pos_ = 0;
    kids[0]->open(ctx);
    Row r;
    while (kids[0]->next(ctx, r)) rows_.push_back(r);
    kids[0]->close();
}

bool SubqueryScan::doNext(ExecCtx&, Row& out) {
    if (pos_ >= rows_.size()) return false;
    if (out.size() != static_cast<std::size_t>(width)) out.resize(static_cast<std::size_t>(width));
    const auto& r = rows_[pos_++];
    std::copy(r.begin(), r.end(), out.begin() + offset_);
    return true;
}

SingleRow::SingleRow(int w) {
    width = w;
    name = "ONE ROW";
}

void SingleRow::doOpen(ExecCtx&, const Row*) {
    done_ = false;
}

bool SingleRow::doNext(ExecCtx&, Row& out) {
    if (done_) return false;
    done_ = true;
    out.assign(static_cast<std::size_t>(width), Value::null());
    return true;
}

ValuesOp::ValuesOp(std::vector<std::vector<ExprPtr>> values) : rows_(std::move(values)) {
    name = "VALUES";
    width = rows_.empty() ? 0 : static_cast<int>(rows_[0].size());
    detail = std::to_string(rows_.size()) + " rows";
}

void ValuesOp::doOpen(ExecCtx&, const Row*) {
    pos_ = 0;
}

bool ValuesOp::doNext(ExecCtx& ctx, Row& out) {
    if (pos_ >= rows_.size()) return false;
    static const Row empty;
    out.clear();
    for (const auto& e : rows_[pos_]) out.push_back(eval(*e, empty, ctx));
    ++pos_;
    return true;
}

Filter::Filter(OpPtr child, ExprPtr c) : cond(std::move(c)) {
    width = child->width;
    name = "FILTER";
    detail = cond->toString();
    kids.push_back(std::move(child));
}

void Filter::doOpen(ExecCtx& ctx, const Row* params) {
    kids[0]->open(ctx, params);
}

bool Filter::doNext(ExecCtx& ctx, Row& out) {
    while (kids[0]->next(ctx, out))
        if (isTrue(*cond, out, ctx)) return true;
    return false;
}

NestedLoopJoin::NestedLoopJoin(OpPtr left, OpPtr right, ExprPtr cond, bool leftJoin, bool parameterized, int rightOffset, int rightWidth)
    : cond_(std::move(cond)), leftJoin_(leftJoin), parameterized_(parameterized), rOff_(rightOffset), rWidth_(rightWidth) {
    width = left->width;
    name = leftJoin ? "LEFT JOIN (nested loop)" : "NESTED LOOP";
    if (cond_) detail = "on " + cond_->toString();
    kids.push_back(std::move(left));
    kids.push_back(std::move(right));
}

void NestedLoopJoin::doOpen(ExecCtx& ctx, const Row* params) {
    params_ = params;
    kids[0]->open(ctx, params);
    haveLeft_ = false;
    inner_.clear();
    if (!parameterized_) {
        kids[1]->open(ctx, params);
        Row r;
        while (kids[1]->next(ctx, r)) inner_.emplace_back(r.begin() + rOff_, r.begin() + rOff_ + rWidth_);
        kids[1]->close();
    }
}

bool NestedLoopJoin::doNext(ExecCtx& ctx, Row& out) {
    Row right;
    while (true) {
        if (!haveLeft_) {
            if (!kids[0]->next(ctx, left_)) return false;
            if (left_.size() < static_cast<std::size_t>(width)) left_.resize(static_cast<std::size_t>(width));
            haveLeft_ = true;
            matched_ = false;
            if (parameterized_)
                kids[1]->open(ctx, &left_);
            else
                innerPos_ = 0;
        }
        bool got = false;
        if (parameterized_) {
            got = kids[1]->next(ctx, right);
            if (got) {
                out = left_;
                std::copy(right.begin() + rOff_, right.begin() + rOff_ + rWidth_, out.begin() + rOff_);
            }
        } else if (innerPos_ < inner_.size()) {
            got = true;
            out = left_;
            const auto& r = inner_[innerPos_++];
            std::copy(r.begin(), r.end(), out.begin() + rOff_);
        }
        if (got) {
            if (!cond_ || isTrue(*cond_, out, ctx)) {
                matched_ = true;
                return true;
            }
            continue;
        }
        haveLeft_ = false;
        if (leftJoin_ && !matched_) {
            out = left_;
            std::fill(out.begin() + rOff_, out.begin() + rOff_ + rWidth_, Value::null());
            return true;
        }
    }
}

HashJoin::HashJoin(OpPtr left, OpPtr right, std::vector<ExprPtr> leftKeys, std::vector<ExprPtr> rightKeys, ExprPtr residual, bool leftJoin,
                   int rightOffset, int rightWidth)
    : lk_(std::move(leftKeys)),
      rk_(std::move(rightKeys)),
      residual_(std::move(residual)),
      leftJoin_(leftJoin),
      rOff_(rightOffset),
      rWidth_(rightWidth) {
    width = left->width;
    name = leftJoin ? "LEFT JOIN (hash)" : "HASH JOIN";
    for (std::size_t i = 0; i < lk_.size(); ++i) detail += (i > 0 ? " AND " : "") + lk_[i]->toString() + " = " + rk_[i]->toString();
    kids.push_back(std::move(left));
    kids.push_back(std::move(right));
}

void HashJoin::doOpen(ExecCtx& ctx, const Row* params) {
    kids[0]->open(ctx, params);
    table_.clear();
    haveLeft_ = false;
    kids[1]->open(ctx, params);
    Row r;
    Row key;
    while (kids[1]->next(ctx, r)) {
        key.clear();
        bool null = false;
        for (const auto& k : rk_) {
            key.push_back(eval(*k, r, ctx));
            null = null || key.back().isNull();
        }
        if (null) continue;
        table_[key].emplace_back(r.begin() + rOff_, r.begin() + rOff_ + rWidth_);
    }
    kids[1]->close();
}

bool HashJoin::doNext(ExecCtx& ctx, Row& out) {
    Row key;
    while (true) {
        if (!haveLeft_) {
            if (!kids[0]->next(ctx, left_)) return false;
            if (left_.size() < static_cast<std::size_t>(width)) left_.resize(static_cast<std::size_t>(width));
            haveLeft_ = true;
            matched_ = false;
            bucket_ = nullptr;
            bucketPos_ = 0;
            key.clear();
            bool null = false;
            for (const auto& k : lk_) {
                key.push_back(eval(*k, left_, ctx));
                null = null || key.back().isNull();
            }
            if (!null) {
                auto it = table_.find(key);
                if (it != table_.end()) bucket_ = &it->second;
            }
        }
        if (bucket_ != nullptr && bucketPos_ < bucket_->size()) {
            out = left_;
            const auto& r = (*bucket_)[bucketPos_++];
            std::copy(r.begin(), r.end(), out.begin() + rOff_);
            if (!residual_ || isTrue(*residual_, out, ctx)) {
                matched_ = true;
                return true;
            }
            continue;
        }
        haveLeft_ = false;
        if (leftJoin_ && !matched_) {
            out = left_;
            std::fill(out.begin() + rOff_, out.begin() + rOff_ + rWidth_, Value::null());
            return true;
        }
    }
}

// ---- aggregation ---------------------------------------------------------------------------

namespace {

struct AggState {
    std::int64_t count = 0;
    bool allInt = true;
    bool intOverflow = false;
    std::int64_t isum = 0;
    double rsum = 0;
    Value best;
    bool hasBest = false;
    std::string concat;
    bool hasConcat = false;
    std::unique_ptr<std::unordered_set<Value, ValueHash, ValueEq>> seen;
};

void accumulate(AggState& s, const AggSpec& spec, const Row& row, ExecCtx& ctx) {
    if (spec.fn == "count" && !spec.arg) {
        ++s.count;
        return;
    }
    Value v = eval(*spec.arg, row, ctx);
    if (spec.fn == "any") {
        s.best = v;
        s.hasBest = true;
        return;
    }
    if (v.isNull()) return;
    if (spec.distinct) {
        if (!s.seen) s.seen = std::make_unique<std::unordered_set<Value, ValueHash, ValueEq>>();
        if (!s.seen->insert(v).second) return;
    }
    const auto& f = spec.fn;
    if (f == "count") {
        ++s.count;
    } else if (f == "sum" || f == "total" || f == "avg") {
        const Value n = toNumeric(v);
        ++s.count;
        if (n.type() == Type::Integer && s.allInt && !s.intOverflow) {
            const auto x = n.intRef();
            if ((x > 0 && s.isum > INT64_MAX - x) || (x < 0 && s.isum < INT64_MIN - x))
                s.intOverflow = true;
            else
                s.isum += x;
        } else if (n.type() != Type::Integer) {
            s.allInt = false;
        }
        s.rsum += n.asReal();
    } else if (f == "min" || f == "max") {
        if (!s.hasBest || (f == "min" ? Value::compare(v, s.best) < 0 : Value::compare(v, s.best) > 0)) {
            s.best = v;
            s.hasBest = true;
        }
    } else if (f == "group_concat") {
        if (s.hasConcat) s.concat += spec.sep ? eval(*spec.sep, row, ctx).asText() : std::string(",");
        s.concat += v.asText();
        s.hasConcat = true;
    }
}

Value finish(const AggState& s, const AggSpec& spec) {
    const auto& f = spec.fn;
    if (f == "count") return Value::integer(s.count);
    if (f == "sum") {
        if (s.count == 0) return {};
        if (s.allInt) {
            if (s.intOverflow) throw ExecError("integer overflow");
            return Value::integer(s.isum);
        }
        return Value::real(s.rsum);
    }
    if (f == "total") return Value::real(s.rsum);
    if (f == "avg") return s.count == 0 ? Value::null() : Value::real(s.rsum / static_cast<double>(s.count));
    if (f == "min" || f == "max" || f == "any") return s.hasBest ? s.best : Value::null();
    if (f == "group_concat") return s.hasConcat ? Value::text(s.concat) : Value::null();
    return {};
}

}  // namespace

HashAggregate::HashAggregate(OpPtr child, std::vector<ExprPtr> groupBy, std::vector<AggSpec> aggs)
    : groupBy_(std::move(groupBy)), aggs_(std::move(aggs)) {
    width = static_cast<int>(groupBy_.size() + aggs_.size());
    name = groupBy_.empty() ? "AGGREGATE" : "HASH AGGREGATE";
    std::string d;
    if (!groupBy_.empty()) {
        d = "group by ";
        for (std::size_t i = 0; i < groupBy_.size(); ++i) d += (i > 0 ? ", " : "") + groupBy_[i]->toString();
    }
    int shown = 0;
    for (const auto& a : aggs_) {
        if (a.fn == "any") continue;
        d += std::string(d.empty() ? "" : (shown == 0 ? "; " : ", ")) + a.fn + "(" + (a.distinct ? "DISTINCT " : "") +
             (a.arg ? a.arg->toString() : "*") + ")";
        ++shown;
    }
    detail = d;
    kids.push_back(std::move(child));
}

void HashAggregate::doOpen(ExecCtx& ctx, const Row* params) {
    results_.clear();
    pos_ = 0;
    std::unordered_map<Row, std::size_t, RowHash, RowEq> groups;
    std::vector<std::pair<Row, std::vector<AggState>>> states;
    kids[0]->open(ctx, params);
    Row in;
    Row key;
    while (kids[0]->next(ctx, in)) {
        key.clear();
        for (const auto& g : groupBy_) key.push_back(eval(*g, in, ctx));
        auto it = groups.find(key);
        std::size_t idx = 0;
        if (it == groups.end()) {
            idx = states.size();
            groups.emplace(key, idx);
            states.emplace_back(key, std::vector<AggState>(aggs_.size()));
        } else {
            idx = it->second;
        }
        auto& st = states[idx].second;
        for (std::size_t i = 0; i < aggs_.size(); ++i) accumulate(st[i], aggs_[i], in, ctx);
    }
    kids[0]->close();
    if (states.empty() && groupBy_.empty()) states.emplace_back(Row{}, std::vector<AggState>(aggs_.size()));
    for (auto& [k, st] : states) {
        Row r = k;
        for (std::size_t i = 0; i < aggs_.size(); ++i) r.push_back(finish(st[i], aggs_[i]));
        results_.push_back(std::move(r));
    }
}

bool HashAggregate::doNext(ExecCtx&, Row& out) {
    if (pos_ >= results_.size()) return false;
    out = results_[pos_++];
    return true;
}

Project::Project(OpPtr child, std::vector<ExprPtr> e) : exprs(std::move(e)) {
    width = static_cast<int>(exprs.size());
    name = "PROJECT";
    for (std::size_t i = 0; i < exprs.size() && i < 6; ++i) detail += (i > 0 ? ", " : "") + exprs[i]->toString();
    if (exprs.size() > 6) detail += ", …";
    kids.push_back(std::move(child));
}

void Project::doOpen(ExecCtx& ctx, const Row* params) {
    kids[0]->open(ctx, params);
}

bool Project::doNext(ExecCtx& ctx, Row& out) {
    if (!kids[0]->next(ctx, in_)) return false;
    out.resize(exprs.size());
    for (std::size_t i = 0; i < exprs.size(); ++i) out[i] = eval(*exprs[i], in_, ctx);
    return true;
}

Distinct::Distinct(OpPtr child, int keyWidth) : keyWidth_(keyWidth) {
    width = child->width;
    name = "DISTINCT";
    kids.push_back(std::move(child));
}

void Distinct::doOpen(ExecCtx& ctx, const Row* params) {
    seen_.clear();
    kids[0]->open(ctx, params);
}

bool Distinct::doNext(ExecCtx& ctx, Row& out) {
    while (kids[0]->next(ctx, out)) {
        Row key(out.begin(), out.begin() + std::min<std::ptrdiff_t>(keyWidth_, static_cast<std::ptrdiff_t>(out.size())));
        if (seen_.insert(std::move(key)).second) return true;
    }
    return false;
}

Sort::Sort(OpPtr child, std::vector<SortKey> keys) : keys_(std::move(keys)) {
    width = child->width;
    name = "SORT";
    detail = std::to_string(keys_.size()) + (keys_.size() == 1 ? " key" : " keys");
    kids.push_back(std::move(child));
}

void Sort::doOpen(ExecCtx& ctx, const Row* params) {
    rows_.clear();
    pos_ = 0;
    kids[0]->open(ctx, params);
    Row r;
    while (kids[0]->next(ctx, r)) rows_.push_back(r);
    kids[0]->close();
    std::stable_sort(rows_.begin(), rows_.end(), [this](const Row& a, const Row& b) {
        for (const auto& k : keys_) {
            const int c = Value::compare(a[static_cast<std::size_t>(k.column)], b[static_cast<std::size_t>(k.column)]);
            if (c != 0) return k.desc ? c > 0 : c < 0;
        }
        return false;
    });
}

bool Sort::doNext(ExecCtx&, Row& out) {
    if (pos_ >= rows_.size()) return false;
    out = std::move(rows_[pos_++]);
    return true;
}

Limit::Limit(OpPtr child, ExprPtr limit, ExprPtr offset) : limit_(std::move(limit)), offset_(std::move(offset)) {
    width = child->width;
    name = "LIMIT";
    detail = limit_ ? limit_->toString() : "";
    if (offset_) detail += " offset " + offset_->toString();
    kids.push_back(std::move(child));
}

void Limit::doOpen(ExecCtx& ctx, const Row* params) {
    static const Row empty;
    remaining_ = -1;
    skip_ = 0;
    if (limit_) {
        const Value v = eval(*limit_, empty, ctx);
        const Value n = toNumeric(v);
        if (n.type() != Type::Integer) throw ExecError("datatype mismatch in LIMIT");
        remaining_ = n.intRef();
    }
    if (offset_) {
        const Value n = toNumeric(eval(*offset_, empty, ctx));
        if (n.type() != Type::Integer) throw ExecError("datatype mismatch in OFFSET");
        skip_ = std::max<std::int64_t>(0, n.intRef());
    }
    kids[0]->open(ctx, params);
}

bool Limit::doNext(ExecCtx& ctx, Row& out) {
    while (skip_ > 0) {
        if (remaining_ == 0) return false;
        if (!kids[0]->next(ctx, out)) return false;
        --skip_;
    }
    if (remaining_ == 0) return false;
    if (!kids[0]->next(ctx, out)) return false;
    if (remaining_ > 0) --remaining_;
    return true;
}

Trim::Trim(OpPtr child, int keep) {
    width = keep;
    name = "TRIM";
    kids.push_back(std::move(child));
}

void Trim::doOpen(ExecCtx& ctx, const Row* params) {
    kids[0]->open(ctx, params);
}

bool Trim::doNext(ExecCtx& ctx, Row& out) {
    if (!kids[0]->next(ctx, out)) return false;
    out.resize(static_cast<std::size_t>(width));
    return true;
}

SetOp::SetOp(OpPtr left, OpPtr right, CompoundOp op) : op_(op) {
    width = left->width;
    switch (op) {
        case CompoundOp::Union: name = "UNION"; break;
        case CompoundOp::UnionAll: name = "UNION ALL"; break;
        case CompoundOp::Intersect: name = "INTERSECT"; break;
        case CompoundOp::Except: name = "EXCEPT"; break;
    }
    kids.push_back(std::move(left));
    kids.push_back(std::move(right));
}

void SetOp::doOpen(ExecCtx& ctx, const Row* params) {
    out_.clear();
    pos_ = 0;
    stage_ = 0;
    seen_.clear();
    if (op_ == CompoundOp::UnionAll) {
        kids[0]->open(ctx, params);
        return;
    }
    Row r;
    if (op_ == CompoundOp::Union) {
        for (int side = 0; side < 2; ++side) {
            kids[static_cast<std::size_t>(side)]->open(ctx, params);
            while (kids[static_cast<std::size_t>(side)]->next(ctx, r))
                if (seen_.insert(r).second) out_.push_back(r);
            kids[static_cast<std::size_t>(side)]->close();
        }
        return;
    }
    std::unordered_set<Row, RowHash, RowEq> right;
    kids[1]->open(ctx, params);
    while (kids[1]->next(ctx, r)) right.insert(r);
    kids[1]->close();
    kids[0]->open(ctx, params);
    while (kids[0]->next(ctx, r)) {
        const bool inRight = right.count(r) != 0;
        if ((op_ == CompoundOp::Intersect) == inRight && seen_.insert(r).second) out_.push_back(r);
    }
    kids[0]->close();
}

bool SetOp::doNext(ExecCtx& ctx, Row& out) {
    if (op_ == CompoundOp::UnionAll) {
        while (true) {
            if (kids[static_cast<std::size_t>(stage_)]->next(ctx, out)) return true;
            if (stage_ == 1) return false;
            kids[0]->close();
            stage_ = 1;
            kids[1]->open(ctx);
        }
    }
    if (pos_ >= out_.size()) return false;
    out = out_[pos_++];
    return true;
}

}  // namespace tq
