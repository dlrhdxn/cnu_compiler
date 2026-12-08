// TAC optimizer
//   optimizer <input.tac> <output.tac>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

using namespace std;

class OptimizerError : public runtime_error {
public:
    int line;
    OptimizerError(int sourceLine, const string& message)
        : runtime_error(message), line(sourceLine) {}
};

// ─────────────────────────────── i32 연산 ───────────────────────────────

static int32_t wrapI32(int64_t value) {
    return static_cast<int32_t>(static_cast<uint32_t>(static_cast<uint64_t>(value)));
}

static bool isRelational(const string& op) {
    return op == "<" || op == "<=" || op == ">" || op == ">=" ||
           op == "==" || op == "!=";
}

static bool isBinaryOperator(const string& op) {
    return op == "+" || op == "-" || op == "*" || op == "/" || op == "%" ||
           op == "&" || op == "^" || op == "|" || op == "<<" || op == ">>" ||
           isRelational(op);
}

// 0 으로 나누기는 접지 않고 실행 시점에 남긴다.
static optional<int32_t> evaluate(const string& op, int32_t a, int32_t b) {
    const int64_t x = a, y = b;
    if (op == "+") return wrapI32(x + y);
    if (op == "-") return wrapI32(x - y);
    if (op == "*") return wrapI32(x * y);
    if (op == "<<") {
        return wrapI32(static_cast<uint32_t>(a) <<
                       (static_cast<uint32_t>(b) & 31U));
    }
    if (op == ">>") {
        const uint32_t shift = static_cast<uint32_t>(b) & 31U;
        uint32_t result = static_cast<uint32_t>(a) >> shift;
        if (a < 0 && shift != 0) result |= (~uint32_t{0}) << (32U - shift);
        return wrapI32(result);
    }
    if (op == "&") return wrapI32(static_cast<uint32_t>(a) & static_cast<uint32_t>(b));
    if (op == "^") return wrapI32(static_cast<uint32_t>(a) ^ static_cast<uint32_t>(b));
    if (op == "|") return wrapI32(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
    if (op == "/") {
        if (y == 0) return nullopt;
        if (a == numeric_limits<int32_t>::min() && b == -1) return a;
        return wrapI32(x / y);
    }
    if (op == "%") {
        if (y == 0) return nullopt;
        if (a == numeric_limits<int32_t>::min() && b == -1) return 0;
        return a % b;
    }
    if (op == "<") return a < b;
    if (op == "<=") return a <= b;
    if (op == ">") return a > b;
    if (op == ">=") return a >= b;
    if (op == "==") return a == b;
    if (op == "!=") return a != b;
    return nullopt;
}

static int32_t evaluateUnary(const string& op, int32_t a) {
    return op == "-" ? wrapI32(-static_cast<int64_t>(a)) : (a == 0);
}

// ───────────────────────────────── TAC IR ───────────────────────────────────

struct Operand {
    bool constant = false;
    int32_t value = 0;
    string name;

    static Operand literal(int32_t v) { return {true, v, {}}; }
    bool isVar() const { return !constant && !name.empty(); }
    string text() const { return constant ? to_string(value) : name; }
    bool operator==(const Operand& o) const {
        return constant == o.constant && (constant ? value == o.value : name == o.name);
    }
};

struct Instruction {
    enum class Kind {
        Copy, Unary, Binary, Param, Call, PrintI32, PrintBool,
        ArrayCopy, NewArray, ArrayLoad, ArrayStore, ArrayLength, ArrayFill
    };
    Kind kind = Kind::Copy;
    string dest;       // 없으면 빈 문자열
    string op;
    Operand a, b, c;
    string callee;
    size_t count = 0;  // call 인자 수
};

struct Terminator {
    enum class Kind { Jump, Branch, Return, Exit };
    Kind kind = Kind::Exit;
    string op;         // Branch: 빈 문자열이면 "a != 0", 아니면 "a op b"
    Operand a, b;
    bool hasValue = false;  // Return
    string yes, no;    // Jump 는 yes 만 사용
};

// '#' 로 시작하는 label 은 내부용이며, 출력할 때 필요하면 새 이름을 받는다.
struct Block {
    string label;
    vector<Instruction> code;
    Terminator term;
    bool unrolled = false;
};

struct Function {
    string header;
    string name;
    vector<string> params;
    vector<Block> blocks;  // blocks[0] = entry, Exit 블록은 정확히 하나
    int internalLabels = 0;

    string newLabel() { return "#" + to_string(++internalLabels); }
};

static Terminator jumpTo(const string& label) {
    Terminator t;
    t.kind = Terminator::Kind::Jump;
    t.yes = label;
    return t;
}

template <class F>
static void forEachUse(Instruction& i, F f) {
    using K = Instruction::Kind;
    if (i.kind == K::Call) return;
    if (i.a.isVar()) f(i.a);
    if ((i.kind == K::Binary || i.kind == K::ArrayLoad ||
         i.kind == K::ArrayStore || i.kind == K::ArrayFill) && i.b.isVar()) {
        f(i.b);
    }
    if (i.kind == K::ArrayStore && i.c.isVar()) f(i.c);
}

template <class F>
static void forEachUse(Terminator& t, F f) {
    if (t.kind == Terminator::Kind::Branch) {
        if (t.a.isVar()) f(t.a);
        if (!t.op.empty() && t.b.isVar()) f(t.b);
    } else if (t.kind == Terminator::Kind::Return && t.hasValue && t.a.isVar()) {
        f(t.a);
    }
}

static vector<string> successors(const Terminator& t) {
    if (t.kind == Terminator::Kind::Jump) return {t.yes};
    if (t.kind == Terminator::Kind::Branch) {
        if (t.yes == t.no) return {t.yes};
        return {t.yes, t.no};
    }
    return {};
}


// CFG
struct Graph {
    // Label -> block indexing
    map<string, size_t> index;

    // [bb number] -> set of 
    vector<vector<size_t>> succ, pred;

    explicit Graph(const Function& f) : succ(f.blocks.size()), pred(f.blocks.size()) {
        for (size_t i = 0; i < f.blocks.size(); ++i) index[f.blocks[i].label] = i;
        for (size_t i = 0; i < f.blocks.size(); ++i) {
            for (const string& label : successors(f.blocks[i].term)) {
                const size_t target = index.at(label);
                succ[i].push_back(target);
                pred[target].push_back(i);
            }
        }
    }
};

// 쓰기 없이 미리 실행해도 안전한 명령인가 (trap 가능성이 있는 나눗셈 제외)
static bool speculable(const Instruction& i) {
    using K = Instruction::Kind;
    if (i.dest.empty()) return false;
    if (i.kind == K::Copy || i.kind == K::Unary) return true;
    if (i.kind != K::Binary) return false;
    if (i.op == "/") return i.b.constant && i.b.value != 0 && i.b.value != -1;
    if (i.op == "%") return i.b.constant && i.b.value != 0;
    return true;
}

// ───────────────────────────────── 파서 ─────────────────────────────────────

static bool identStart(char c) {
    return isalpha(static_cast<unsigned char>(c)) || c == '_' || c == '$';
}
static bool identChar(char c) {
    return identStart(c) || isdigit(static_cast<unsigned char>(c));
}
static bool digit(char c) { return isdigit(static_cast<unsigned char>(c)); }

static vector<string> tokenize(const string& text, int line) {
    vector<string> tokens;
    size_t p = 0;
    while (p < text.size()) {
        const char c = text[p];
        if (isspace(static_cast<unsigned char>(c))) { ++p; continue; }
        const size_t start = p;
        if (identStart(c)) {
            while (p < text.size() && identChar(text[p])) ++p;
        } else if (digit(c) || (c == '-' && p + 1 < text.size() && digit(text[p + 1]))) {
            ++p;
            while (p < text.size() && digit(text[p])) ++p;
        } else if (p + 1 < text.size() &&
                   ((c == '<' && (text[p + 1] == '<' || text[p + 1] == '=')) ||
                    (c == '>' && (text[p + 1] == '>' || text[p + 1] == '=')) ||
                    (text[p + 1] == '=' && string("=!").find(c) != string::npos))) {
            p += 2;
        } else if (string("=+-*/%&^|<>!(),:[]").find(c) != string::npos) {
            ++p;
        } else {
            throw OptimizerError(line, string("unexpected character '") + c + "'");
        }
        tokens.push_back(text.substr(start, p - start));
    }
    return tokens;
}

static string identifier(const string& token, int line, const string& what) {
    if (token.empty() || !identStart(token[0]) ||
        !all_of(token.begin(), token.end(), identChar)) {
        throw OptimizerError(line, what + " must be an identifier");
    }
    return token;
}

static Operand operand(const string& token, int line) {
    if (!token.empty() && identStart(token[0])) {
        return {false, 0, identifier(token, line, "operand")};
    }
    try {
        size_t used = 0;
        const long long v = stoll(token, &used);
        if (used == token.size() && v >= numeric_limits<int32_t>::min() &&
            v <= numeric_limits<int32_t>::max()) {
            return Operand::literal(static_cast<int32_t>(v));
        }
    } catch (const logic_error&) {
    }
    throw OptimizerError(line, "invalid i32 operand: " + token);
}

static size_t argumentCount(const string& token, int line) {
    if (token.empty() || token.size() > 9 || !all_of(token.begin(), token.end(), digit)) {
        throw OptimizerError(line, "invalid call argument count");
    }
    return stoul(token);
}

struct CallSite { string callee; size_t count; int line; };

class FunctionBuilder {
    Function& f;
    Block current;
    set<string> defined;
    vector<pair<string, int>> referenced;

    void close(Terminator term, string nextLabel) {
        current.term = std::move(term);
        f.blocks.push_back(std::move(current));
        current = Block{};
        current.label = std::move(nextLabel);
    }

public:
    explicit FunctionBuilder(Function& function) : f(function) { current.label = f.newLabel(); }

    void add(const vector<string>& t, int line, vector<CallSite>& calls) {
        using IK = Instruction::Kind;
        using TK = Terminator::Kind;
        const size_t n = t.size();
        auto target = [&](const string& token) {
            const string label = identifier(token, line, "label");
            referenced.push_back({label, line});
            return label;
        };
        auto call = [&](const string& dest, const string& callee, const string& count) {
            Instruction i;
            i.kind = IK::Call;
            i.dest = dest;
            i.callee = identifier(callee, line, "function name");
            i.count = argumentCount(count, line);
            calls.push_back({i.callee, i.count, line});
            current.code.push_back(i);
        };

        if (n == 2 && t[1] == ":") {
            const string label = identifier(t[0], line, "label");
            if (label[0] != 'L') throw OptimizerError(line, "labels must start with 'L'");
            if (!defined.insert(label).second) throw OptimizerError(line, "duplicate label: " + label);
            close(jumpTo(label), label);
        } else if (t[0] == "goto" && n == 2) {
            close(jumpTo(target(t[1])), f.newLabel());
        } else if ((t[0] == "if" || t[0] == "ifFalse") && n == 4 && t[2] == "goto") {
            const string next = f.newLabel(), label = target(t[3]);
            Terminator branch;
            branch.kind = TK::Branch;
            branch.a = operand(t[1], line);
            branch.yes = t[0] == "if" ? label : next;
            branch.no = t[0] == "if" ? next : label;
            close(branch, next);
        } else if (t[0] == "if" && n == 6 && isRelational(t[2]) && t[4] == "goto") {
            const string next = f.newLabel();
            Terminator branch;
            branch.kind = TK::Branch;
            branch.a = operand(t[1], line);
            branch.op = t[2];
            branch.b = operand(t[3], line);
            branch.yes = target(t[5]);
            branch.no = next;
            close(branch, next);
        } else if (t[0] == "return" && n <= 2) {
            Terminator ret;
            ret.kind = TK::Return;
            ret.hasValue = n == 2;
            if (ret.hasValue) ret.a = operand(t[1], line);
            close(ret, f.newLabel());
        } else if ((t[0] == "param" || t[0] == "print_i32" || t[0] == "print_bool") && n == 2) {
            Instruction i;
            i.kind = t[0] == "param" ? IK::Param : t[0] == "print_i32" ? IK::PrintI32 : IK::PrintBool;
            i.a = operand(t[1], line);
            current.code.push_back(i);
        } else if (t[0] == "call" && n == 4 && t[2] == ",") {
            call("", t[1], t[3]);
        } else if (t[0] == "arrayfill" && n == 3) {
            Instruction i;
            i.kind = IK::ArrayFill;
            i.a = operand(t[1], line);
            i.b = operand(t[2], line);
            current.code.push_back(i);
        } else if (n == 4 && t[1] == "=" && t[2] == "arraycopy") {
            Instruction i;
            i.kind = IK::ArrayCopy;
            i.dest = identifier(t[0], line, "destination");
            i.a = operand(t[3], line);
            current.code.push_back(i);
        } else if (n == 4 && t[1] == "=" && t[2] == "arraylength") {
            Instruction i;
            i.kind = IK::ArrayLength;
            i.dest = identifier(t[0], line, "destination");
            i.a = operand(t[3], line);
            current.code.push_back(i);
        } else if (n == 5 && t[1] == "=" && t[2] == "newarray" &&
                   (t[3] == "i32" || t[3] == "bool")) {
            Instruction i;
            i.kind = IK::NewArray;
            i.dest = identifier(t[0], line, "destination");
            i.op = t[3];
            i.a = operand(t[4], line);
            current.code.push_back(i);
        } else if (n == 6 && t[1] == "=" && t[3] == "[" && t[5] == "]") {
            Instruction i;
            i.kind = IK::ArrayLoad;
            i.dest = identifier(t[0], line, "destination");
            i.a = operand(t[2], line);
            i.b = operand(t[4], line);
            current.code.push_back(i);
        } else if (n == 6 && t[1] == "[" && t[3] == "]" && t[4] == "=") {
            Instruction i;
            i.kind = IK::ArrayStore;
            i.a = operand(t[0], line);
            i.b = operand(t[2], line);
            i.c = operand(t[5], line);
            current.code.push_back(i);
        } else if (n >= 3 && t[1] == "=") {
            Instruction i;
            i.dest = identifier(t[0], line, "destination");
            if (n == 6 && t[2] == "call" && t[4] == ",") {
                call(i.dest, t[3], t[5]);
                return;
            }
            if (n == 3) {
                i.a = operand(t[2], line);
            } else if (n == 4 && (t[2] == "-" || t[2] == "!")) {
                i.kind = IK::Unary;
                i.op = t[2];
                i.a = operand(t[3], line);
            } else if (n == 5 && isBinaryOperator(t[3])) {
                i.kind = IK::Binary;
                i.a = operand(t[2], line);
                i.op = t[3];
                i.b = operand(t[4], line);
            } else {
                throw OptimizerError(line, "unsupported TAC instruction");
            }
            current.code.push_back(i);
        } else {
            throw OptimizerError(line, "unsupported TAC instruction");
        }
    }

    void finish() {
        for (const auto& [label, line] : referenced) {
            if (!defined.count(label)) throw OptimizerError(line, "undefined label: " + label);
        }
        const string exit = f.newLabel();
        close(jumpTo(exit), exit);
        close(Terminator{}, "");
    }
};

static vector<Function> readTac(istream& input) {
    vector<Function> functions;
    vector<CallSite> calls;
    optional<Function> current;
    optional<FunctionBuilder> builder;
    set<string> names;
    string text;
    int line = 0;
    while (getline(input, text)) {
        ++line;
        const vector<string> t = tokenize(text, line);
        if (t.empty()) continue;
        if (!current) {
            if (t.size() < 4 || t[0] != "func" || t[2] != "(" || t.back() != ")") {
                throw OptimizerError(line, "expected function header");
            }
            current.emplace();
            current->header = text;
            current->name = identifier(t[1], line, "function name");
            if (!names.insert(current->name).second) {
                throw OptimizerError(line, "duplicate function: " + current->name);
            }
            const size_t inner = t.size() - 4;
            if (inner != 0 && inner % 2 == 0) throw OptimizerError(line, "invalid function parameter list");
            set<string> seen;
            for (size_t i = 3; i + 1 < t.size(); i += 2) {
                if (i + 2 < t.size() && t[i + 1] != ",") {
                    throw OptimizerError(line, "function parameters must be separated by ','");
                }
                const string p = identifier(t[i], line, "parameter");
                if (!seen.insert(p).second) throw OptimizerError(line, "duplicate parameter: " + p);
                current->params.push_back(p);
            }
            builder.emplace(*current);
        } else if (t.size() == 1 && t[0] == "endfunc") {
            builder->finish();
            builder.reset();
            functions.push_back(std::move(*current));
            current.reset();
        } else if (t[0] == "func") {
            throw OptimizerError(line, "missing endfunc");
        } else {
            builder->add(t, line, calls);
        }
    }
    if (input.bad()) throw OptimizerError(line, "failed to read TAC input");
    if (current) throw OptimizerError(line, "missing endfunc");
    if (functions.empty()) throw OptimizerError(0, "TAC input contains no functions");

    map<string, size_t> arity;
    for (const Function& f : functions) arity[f.name] = f.params.size();
    for (const CallSite& c : calls) {
        if (!arity.count(c.callee)) throw OptimizerError(c.line, "undefined function: " + c.callee);
        if (arity[c.callee] != c.count) throw OptimizerError(c.line, "wrong argument count for function " + c.callee);
    }
    return functions;
}

// ───────────────────────────── 1. CFG 정리 ──────────────────────────────────

static bool simplifyCfg(Function& f) {
    bool any = false;
    for (bool changed = true; changed; any |= changed) {
        changed = false;
        {   // 빈 블록을 건너뛰도록 jump 를 연결
            const Graph g(f);
            auto resolve = [&](const string& start) {
                string label = start;
                set<string> seen;
                while (true) {
                    const Block& b = f.blocks[g.index.at(label)];
                    if (!b.code.empty() || b.term.kind != Terminator::Kind::Jump) return label;
                    if (!seen.insert(label).second) return start;  // 빈 무한루프
                    label = b.term.yes;
                }
            };
            auto retarget = [&](string& label) {
                const string next = resolve(label);
                if (next != label) { label = next; changed = true; }
            };
            for (Block& b : f.blocks) {
                if (b.term.kind == Terminator::Kind::Jump) retarget(b.term.yes);
                if (b.term.kind == Terminator::Kind::Branch) {
                    retarget(b.term.yes);
                    retarget(b.term.no);
                    if (b.term.yes == b.term.no) { b.term = jumpTo(b.term.yes); changed = true; }
                }
            }

            // entry 가 빈 jump 뿐이면 다음 블록을 entry 로 삼는다
            const Block& entry = f.blocks[0];
            const bool entryTargeted = any_of(f.blocks.begin(), f.blocks.end(), [&](const Block& b) {
                const auto next = successors(b.term);
                return find(next.begin(), next.end(), entry.label) != next.end();
            });
            if (!entryTargeted && entry.code.empty() && entry.term.kind == Terminator::Kind::Jump) {
                const size_t next = g.index.at(resolve(entry.term.yes));
                if (next != 0 && f.blocks[next].term.kind != Terminator::Kind::Exit) {
                    Block moved = f.blocks[next];
                    f.blocks.erase(f.blocks.begin() + next);
                    f.blocks[0] = std::move(moved);
                    changed = true;
                    continue;
                }
            }
        }
        {   // 도달 불가 블록 제거 (Exit 블록은 유지)
            const Graph g(f);
            vector<bool> reached(f.blocks.size(), false);
            vector<size_t> work = {0};
            reached[0] = true;
            while (!work.empty()) {
                const size_t b = work.back();
                work.pop_back();
                for (size_t s : g.succ[b]) {
                    if (!reached[s]) { reached[s] = true; work.push_back(s); }
                }
            }
            vector<Block> kept;
            for (size_t i = 0; i < f.blocks.size(); ++i) {
                if (reached[i] || f.blocks[i].term.kind == Terminator::Kind::Exit) {
                    kept.push_back(std::move(f.blocks[i]));
                } else {
                    changed = true;
                }
            }
            f.blocks = std::move(kept);
        }
        {   // predecessor 가 하나뿐인 직선 블록 병합
            const Graph g(f);
            for (size_t a = 0; a < f.blocks.size(); ++a) {
                if (f.blocks[a].term.kind != Terminator::Kind::Jump) continue;
                const size_t b = g.index.at(f.blocks[a].term.yes);
                if (a == b || b == 0 || g.pred[b].size() != 1 ||
                    f.blocks[b].term.kind == Terminator::Kind::Exit) continue;
                auto& into = f.blocks[a].code;
                into.insert(into.end(), f.blocks[b].code.begin(), f.blocks[b].code.end());
                f.blocks[a].term = f.blocks[b].term;
                f.blocks.erase(f.blocks.begin() + b);
                changed = true;
                break;
            }
        }
    }
    return any;
}

// ───────────────── 공용 forward dataflow (낙관적, 교집합 meet) ───────────────

// edges(terminator, 블록 끝 상태) 는 {다음 블록 label, 그 간선에서의 상태} 목록을 돌려준다.
template <class State, class Transfer, class Edges>
static vector<optional<State>> forward(const Function& f, Transfer transfer, Edges edges) {
    const Graph g(f);
    vector<optional<State>> in(f.blocks.size());
    in[0] = State{};
    set<size_t> work = {0};
    while (!work.empty()) {
        const size_t b = *work.begin();
        work.erase(work.begin());
        State state = *in[b];
        for (const Instruction& i : f.blocks[b].code) transfer(i, state);
        for (const auto& [label, along] : edges(f.blocks[b].term, state)) {
            const size_t s = g.index.at(label);
            if (!in[s]) {
                in[s] = along;
                work.insert(s);
                continue;
            }
            bool shrunk = false;
            for (auto it = in[s]->begin(); it != in[s]->end();) {
                const auto other = along.find(it->first);
                if (other == along.end() || other->second != it->second) {
                    it = in[s]->erase(it);
                    shrunk = true;
                } else {
                    ++it;
                }
            }
            if (shrunk) work.insert(s);
        }
    }
    return in;
}

// ──────────── 2. Folding: 조건부 상수 전파 + 대수 단순화 + 분기 접기 ────────────
// if/while 의 상수 조건, &&/|| 의 상수 피연산자, 도달 불가 분기는 모두 여기서 접힌다.

using Constants = map<string, int32_t>;

static Operand known(const Operand& o, const Constants& c) {
    if (!o.isVar()) return o;
    const auto it = c.find(o.name);
    return it == c.end() ? o : Operand::literal(it->second);
}

static optional<int32_t> constantResult(const Instruction& i, const Constants& c) {
    using K = Instruction::Kind;
    if (i.kind == K::Call) return nullopt;
    const Operand a = known(i.a, c);
    if (!a.constant) return nullopt;
    if (i.kind == K::Copy) return a.value;
    if (i.kind == K::Unary) return evaluateUnary(i.op, a.value);
    const Operand b = known(i.b, c);
    if (i.kind != K::Binary || !b.constant) return nullopt;
    return evaluate(i.op, a.value, b.value);
}

static void transferConstants(const Instruction& i, Constants& c) {
    if (i.dest.empty()) return;
    if (const auto v = constantResult(i, c)) c[i.dest] = *v;
    else c.erase(i.dest);
}

static optional<bool> branchOutcome(const Terminator& t, const Constants& c) {
    const Operand a = known(t.a, c);
    if (t.op.empty()) {
        if (a.constant) return a.value != 0;
        return nullopt;
    }
    const Operand b = known(t.b, c);
    if (a.constant && b.constant) return *evaluate(t.op, a.value, b.value) != 0;
    if (a == b) return t.op == "==" || t.op == "<=" || t.op == ">=";
    return nullopt;
}

// 분기를 지나왔다는 사실 자체가 정보다: "if x goto L" 을 통과(fall through)하면 x == 0 이고,
// "if x == 3 goto L" 로 점프했다면 x == 3 이다.
static vector<pair<string, Constants>> constantEdges(const Terminator& t, const Constants& c) {
    if (t.kind != Terminator::Kind::Branch) {
        vector<pair<string, Constants>> edges;
        for (const string& label : successors(t)) edges.push_back({label, c});
        return edges;
    }
    if (const auto taken = branchOutcome(t, c)) return {{*taken ? t.yes : t.no, c}};
    if (t.yes == t.no) return {{t.yes, c}};

    Constants yes = c, no = c;
    if (t.op.empty()) {
        if (t.a.isVar()) no[t.a.name] = 0;
    } else {
        auto learn = [&](const Operand& variable, const Operand& value) {
            if (!variable.isVar() || !value.constant) return;
            if (t.op == "==") yes[variable.name] = value.value;
            if (t.op == "!=") no[variable.name] = value.value;
        };
        learn(t.a, t.b);
        learn(t.b, t.a);
    }
    return {{t.yes, std::move(yes)}, {t.no, std::move(no)}};
}

static vector<optional<Constants>> analyzeConstants(const Function& f) {
    return forward<Constants>(f, transferConstants, constantEdges);
}

static bool simplifyAlgebra(Instruction& i) {
    if (i.kind != Instruction::Kind::Binary) return false;
    const Operand a = i.a, b = i.b;
    const string op = i.op;
    auto is = [](const Operand& o, int32_t v) { return o.constant && o.value == v; };
    optional<Operand> r;
    if (a == b && op == "-") r = Operand::literal(0);
    else if (a == b && isRelational(op)) r = Operand::literal(op == "==" || op == "<=" || op == ">=");
    else if (a == b && op == "^") r = Operand::literal(0);
    else if (a == b && (op == "&" || op == "|")) r = a;
    else if (op == "+" && is(b, 0)) r = a;
    else if (op == "+" && is(a, 0)) r = b;
    else if (op == "-" && is(b, 0)) r = a;
    else if (op == "*" && (is(a, 0) || is(b, 0))) r = Operand::literal(0);
    else if (op == "*" && is(b, 1)) r = a;
    else if (op == "*" && is(a, 1)) r = b;
    else if (op == "%" && (is(b, 1) || is(b, -1))) r = Operand::literal(0);
    else if (op == "&" && (is(a, 0) || is(b, 0))) r = Operand::literal(0);
    else if (op == "&" && is(a, -1)) r = b;
    else if (op == "&" && is(b, -1)) r = a;
    else if (op == "|" && is(a, 0)) r = b;
    else if (op == "|" && is(b, 0)) r = a;
    else if (op == "|" && (is(a, -1) || is(b, -1))) r = Operand::literal(-1);
    else if (op == "^" && is(a, 0)) r = b;
    else if (op == "^" && is(b, 0)) r = a;
    else if ((op == "<<" || op == ">>") && is(b, 0)) r = a;
    else if (op == "/" && is(b, 1)) r = a;
    if (!r) return false;
    i.kind = Instruction::Kind::Copy;
    i.a = *r;
    i.b = {};
    i.op.clear();
    return true;
}

static bool strengthReduceMultiplications(Function& f) {
    set<string> usedNames(f.params.begin(), f.params.end());
    for (const Block& block : f.blocks) {
        for (const Instruction& instruction : block.code) {
            if (!instruction.dest.empty()) usedNames.insert(instruction.dest);
            Instruction uses = instruction;
            forEachUse(uses, [&](Operand& operand) {
                if (operand.isVar()) usedNames.insert(operand.name);
            });
        }
        Terminator uses = block.term;
        forEachUse(uses, [&](Operand& operand) {
            if (operand.isVar()) usedNames.insert(operand.name);
        });
    }

    size_t nextTemp = 0;
    auto newTemp = [&]() {
        string name;
        do {
            name = "__sr" + to_string(++nextTemp);
        } while (!usedNames.insert(name).second);
        return name;
    };

    bool changed = false;
    for (Block& block : f.blocks) {
        vector<Instruction> rewritten;
        for (const Instruction& instruction : block.code) {
            if (instruction.kind != Instruction::Kind::Binary || instruction.op != "*" ||
                instruction.a.constant == instruction.b.constant) {
                rewritten.push_back(instruction);
                continue;
            }

            const Operand value = instruction.a.constant ? instruction.b : instruction.a;
            const int32_t factor = instruction.a.constant
                ? instruction.a.value
                : instruction.b.value;
            if (factor == 0 || factor == 1) {
                rewritten.push_back(instruction);
                continue;
            }

            const bool negative = factor < 0;
            uint64_t magnitude = negative
                ? static_cast<uint64_t>(-static_cast<int64_t>(factor))
                : static_cast<uint64_t>(factor);
            vector<unsigned> bits;
            for (unsigned bit = 0; magnitude != 0; ++bit, magnitude >>= 1) {
                if ((magnitude & 1U) != 0) bits.push_back(bit);
            }
            if (bits.size() > 2) {
                rewritten.push_back(instruction);
                continue;
            }

            if (bits.size() == 1 && !negative) {
                Instruction shift;
                shift.kind = Instruction::Kind::Binary;
                shift.dest = instruction.dest;
                shift.op = "<<";
                shift.a = value;
                shift.b = Operand::literal(static_cast<int32_t>(bits[0]));
                rewritten.push_back(std::move(shift));
                changed = true;
                continue;
            }

            vector<Operand> terms;
            for (unsigned bit : bits) {
                if (bit == 0) {
                    terms.push_back(value);
                    continue;
                }
                const string temp = newTemp();
                Instruction shift;
                shift.kind = Instruction::Kind::Binary;
                shift.dest = temp;
                shift.op = "<<";
                shift.a = value;
                shift.b = Operand::literal(static_cast<int32_t>(bit));
                rewritten.push_back(std::move(shift));
                terms.push_back({false, 0, temp});
            }

            Operand accumulator = terms.front();
            for (size_t term = 1; term < terms.size(); ++term) {
                const bool finalSum = term + 1 == terms.size();
                const string dest = finalSum && !negative ? instruction.dest : newTemp();
                Instruction sum;
                sum.kind = Instruction::Kind::Binary;
                sum.dest = dest;
                sum.op = "+";
                sum.a = accumulator;
                sum.b = terms[term];
                rewritten.push_back(std::move(sum));
                accumulator = {false, 0, dest};
            }

            if (negative) {
                Instruction negate;
                negate.kind = Instruction::Kind::Unary;
                negate.dest = instruction.dest;
                negate.op = "-";
                negate.a = accumulator;
                rewritten.push_back(std::move(negate));
            } else if (accumulator.name != instruction.dest) {
                Instruction copy;
                copy.kind = Instruction::Kind::Copy;
                copy.dest = instruction.dest;
                copy.a = accumulator;
                rewritten.push_back(std::move(copy));
            }
            changed = true;
        }
        block.code = std::move(rewritten);
    }
    return changed;
}

static bool foldConstants(Function& f) {
    const auto in = analyzeConstants(f);
    bool changed = false;
    for (size_t b = 0; b < f.blocks.size(); ++b) {
        if (!in[b]) continue;
        Constants c = *in[b];
        auto substitute = [&](Operand& o) {
            const Operand v = known(o, c);
            if (v.constant) { o = v; changed = true; }
        };
        for (Instruction& i : f.blocks[b].code) {
            forEachUse(i, substitute);
            if (i.kind == Instruction::Kind::Unary || i.kind == Instruction::Kind::Binary) {
                if (const auto v = constantResult(i, c)) {
                    i.kind = Instruction::Kind::Copy;
                    i.a = Operand::literal(*v);
                    i.b = {};
                    i.op.clear();
                    changed = true;
                } else {
                    changed |= simplifyAlgebra(i);
                }
            }
            transferConstants(i, c);
        }
        Terminator& t = f.blocks[b].term;
        forEachUse(t, substitute);
        if (t.kind == Terminator::Kind::Branch) {
            if (const auto taken = branchOutcome(t, c)) {
                t = jumpTo(*taken ? t.yes : t.no);
                changed = true;
            }
        }
    }
    return changed;
}

// ───────────────────────────── 3. 전역 복사 전파 ─────────────────────────────

using Copies = map<string, string>;  // x -> y : 지금 x == y

static void transferCopies(const Instruction& i, Copies& c) {
    if (i.dest.empty()) return;
    string source;
    if (i.kind == Instruction::Kind::Copy && i.a.isVar()) {
        const auto root = c.find(i.a.name);
        source = root == c.end() ? i.a.name : root->second;
        if (source == i.dest) return;  // 값이 바뀌지 않는다
    }
    c.erase(i.dest);
    for (auto it = c.begin(); it != c.end();) {
        if (it->second == i.dest) it = c.erase(it);
        else ++it;
    }
    if (!source.empty()) c[i.dest] = source;
}

static bool propagateCopies(Function& f) {
    const auto in = forward<Copies>(f, transferCopies,
        [](const Terminator& t, const Copies& c) {
            vector<pair<string, Copies>> edges;
            for (const string& label : successors(t)) edges.push_back({label, c});
            return edges;
        });
    bool changed = false;
    for (size_t b = 0; b < f.blocks.size(); ++b) {
        if (!in[b]) continue;
        Copies c = *in[b];
        auto substitute = [&](Operand& o) {
            const auto it = c.find(o.name);
            if (it != c.end()) { o.name = it->second; changed = true; }
        };
        vector<Instruction> code;
        for (Instruction i : f.blocks[b].code) {
            forEachUse(i, substitute);
            if (i.kind == Instruction::Kind::Copy && i.a.isVar() && i.a.name == i.dest) {
                changed = true;  // x = x
                continue;
            }
            transferCopies(i, c);
            code.push_back(std::move(i));
        }
        f.blocks[b].code = std::move(code);
        forEachUse(f.blocks[b].term, substitute);
    }
    return changed;
}

// ─────────────────────── 4. 블록 내 공통 부분식 제거 ─────────────────────────

static bool localCse(Function& f) {
    using Key = tuple<string, string, string>;
    bool changed = false;
    for (Block& block : f.blocks) {
        map<Key, string> available;
        for (Instruction& i : block.code) {
            optional<Key> key;
            if (i.kind == Instruction::Kind::Unary) {
                key = Key{"u" + i.op, i.a.text(), ""};
            } else if (i.kind == Instruction::Kind::Binary) {
                string a = i.a.text(), b = i.b.text();
                if ((i.op == "+" || i.op == "*" || i.op == "==" || i.op == "!=") && b < a) swap(a, b);
                key = Key{i.op, a, b};
            }
            if (key) {
                const auto found = available.find(*key);
                if (found != available.end()) {
                    i.kind = Instruction::Kind::Copy;
                    i.a = {false, 0, found->second};
                    i.b = {};
                    i.op.clear();
                    key.reset();
                    changed = true;
                }
            }
            if (i.dest.empty()) continue;
            for (auto it = available.begin(); it != available.end();) {
                if (it->second == i.dest || get<1>(it->first) == i.dest || get<2>(it->first) == i.dest) {
                    it = available.erase(it);
                } else {
                    ++it;
                }
            }
            if (key && get<1>(*key) != i.dest && get<2>(*key) != i.dest) available[*key] = i.dest;
        }
    }
    return changed;
}

// ──────────────────── 5. "t = a op b; x = t"  →  "x = a op b" ────────────────

static map<string, int> definitionCounts(const Function& f) {
    map<string, int> defs;
    for (const string& p : f.params) ++defs[p];
    for (const Block& b : f.blocks) {
        for (const Instruction& i : b.code) {
            if (!i.dest.empty()) ++defs[i.dest];
        }
    }
    return defs;
}

static bool coalesce(Function& f) {
    map<string, int> defs = definitionCounts(f), uses;
    auto count = [&](Operand& o) { ++uses[o.name]; };
    for (Block& b : f.blocks) {
        for (Instruction& i : b.code) forEachUse(i, count);
        forEachUse(b.term, count);
    }
    bool changed = false;
    for (Block& b : f.blocks) {
        for (size_t i = 0; i + 1 < b.code.size(); ++i) {
            const string temp = b.code[i].dest;
            const Instruction& next = b.code[i + 1];
            if (temp.empty() || next.kind != Instruction::Kind::Copy || !next.a.isVar() ||
                next.a.name != temp || defs[temp] != 1 || uses[temp] != 1) continue;
            b.code[i].dest = next.dest;
            b.code.erase(b.code.begin() + i + 1);
            changed = true;
        }
    }
    return changed;
}

// ─────────────────────────── 6. 죽은 코드 제거 ──────────────────────────────

static void stepBackward(Instruction& i, set<string>& live) {
    if (!i.dest.empty()) live.erase(i.dest);
    forEachUse(i, [&](Operand& o) { live.insert(o.name); });
}

// 각 블록 입구에서 살아있는 변수
static vector<set<string>> liveness(Function& f, const Graph& g) {
    vector<set<string>> in(f.blocks.size());
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t b = f.blocks.size(); b-- > 0;) {
            set<string> live;
            for (size_t s : g.succ[b]) live.insert(in[s].begin(), in[s].end());
            forEachUse(f.blocks[b].term, [&](Operand& o) { live.insert(o.name); });
            for (size_t i = f.blocks[b].code.size(); i-- > 0;) stepBackward(f.blocks[b].code[i], live);
            if (live != in[b]) { in[b] = std::move(live); changed = true; }
        }
    }
    return in;
}

static bool eliminateDeadCode(Function& f) {
    const Graph g(f);
    const auto in = liveness(f, g);
    bool changed = false;
    for (size_t b = 0; b < f.blocks.size(); ++b) {
        Block& block = f.blocks[b];
        set<string> live;
        for (size_t s : g.succ[b]) live.insert(in[s].begin(), in[s].end());
        forEachUse(block.term, [&](Operand& o) { live.insert(o.name); });
        vector<Instruction> kept;
        for (size_t k = block.code.size(); k-- > 0;) {
            Instruction i = block.code[k];
            if (!i.dest.empty() && !live.count(i.dest)) {
                if (speculable(i)) { changed = true; continue; }
                if (i.kind == Instruction::Kind::Call) { i.dest.clear(); changed = true; }
            }
            stepBackward(i, live);
            kept.push_back(std::move(i));
        }
        reverse(kept.begin(), kept.end());
        block.code = std::move(kept);
    }
    return changed;
}

// ─────────────────────── 7. 루프 불변 코드 이동 (LICM) ───────────────────────
static vector<set<size_t>> dominators(const Graph& g) {
    const size_t n = g.succ.size();
    set<size_t> all;
    for (size_t i = 0; i < n; ++i) all.insert(i);
    vector<set<size_t>> dom(n, all);
    dom[0] = {0};
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t b = 1; b < n; ++b) {
            if (g.pred[b].empty()) continue;
            
            //pred 의 dom 들 모두 교집합
            set<size_t> next = dom[g.pred[b][0]];
            for (size_t p : g.pred[b]) {
                for (auto it = next.begin(); it != next.end();) {
                    if (dom[p].count(*it)) ++it;
                    else it = next.erase(it);
                }
            }
            next.insert(b);
            if (next != dom[b]) { dom[b] = std::move(next); changed = true; }
        }
    }
    return dom;
}

// header 별 natural loop
static map<size_t, set<size_t>> naturalLoops(const Graph& g) {
    const auto dom = dominators(g);
    map<size_t, set<size_t>> loops;
    for (size_t tail = 0; tail < g.succ.size(); ++tail) {
        for (size_t header : g.succ[tail]) {
            if (!dom[tail].count(header)) continue;
            set<size_t>& body = loops[header];
            body.insert(header);
            vector<size_t> work = {tail};
            while (!work.empty()) {
                const size_t b = work.back();
                work.pop_back();
                if (!body.insert(b).second) continue;
                work.insert(work.end(), g.pred[b].begin(), g.pred[b].end());
            }
        }
    }
    return loops;
}

static bool hoistInvariants(Function& f, const set<string>& pure) {
    const Graph g(f);
    const auto live = liveness(f, g);
    const auto defs = definitionCounts(f);

    for (const auto& [header, loop] : naturalLoops(g)) {
        set<string> variant;  // 루프 안에서 정의되는 변수
        for (size_t b : loop) {
            for (const Instruction& i : f.blocks[b].code) {
                if (!i.dest.empty()) variant.insert(i.dest);
            }
        }
        auto invariant = [&](const Operand& o) { return o.constant || !variant.count(o.name); };
        // 함수 전체에서 정의가 하나뿐이어야 한다 (&&, || 의 temp 는 정의가 둘)
        auto movableDest = [&](const string& d) {
            return !d.empty() && defs.at(d) == 1 && variant.count(d) && !live[header].count(d);
        };

        vector<Instruction> hoisted;
        for (bool progress = true; progress;) {
            progress = false;
            for (size_t b : loop) {
                auto& code = f.blocks[b].code;
                for (size_t k = 0; k < code.size(); ++k) {
                    const Instruction& i = code[k];
                    if (!movableDest(i.dest)) continue;
                    size_t first = k;
                    if (speculable(i)) {
                        if (!invariant(i.a) || (i.kind == Instruction::Kind::Binary && !invariant(i.b))) continue;
                    } else if (i.kind == Instruction::Kind::Call && pure.count(i.callee) && i.count <= k) {
                        first = k - i.count;
                        bool ok = true;
                        for (size_t p = first; p < k; ++p) {
                            ok = ok && code[p].kind == Instruction::Kind::Param && invariant(code[p].a);
                        }
                        if (!ok) continue;
                    } else {
                        continue;
                    }
                    variant.erase(i.dest);
                    hoisted.insert(hoisted.end(), code.begin() + first, code.begin() + k + 1);
                    code.erase(code.begin() + first, code.begin() + k + 1);
                    k = first - 1;  // 루프의 ++k 로 first 가 된다
                    progress = true;
                }
            }
        }
        if (hoisted.empty()) continue;

        Block preheader;
        preheader.label = f.newLabel();
        preheader.code = std::move(hoisted);
        const string target = f.blocks[header].label;
        preheader.term = jumpTo(target);
        for (size_t p : g.pred[header]) {
            if (loop.count(p)) continue;
            Terminator& t = f.blocks[p].term;
            if (t.yes == target) t.yes = preheader.label;
            if (t.no == target) t.no = preheader.label;
        }
        f.blocks.insert(f.blocks.begin() + header, std::move(preheader));
        return true;
    }
    return false;
}

// ───────────────────────────── 8. Loop unrolling ────────────────────────────

static bool unrollLoops(Function& f) {
    constexpr int64_t factor = 4;
    constexpr size_t maxBody = 32;
    constexpr size_t maxFullUnrollInstructions = 128;
    const Graph g(f);
    const auto constants = analyzeConstants(f);
    bool changed = false;
    const size_t originalBlockCount = f.blocks.size();

    for (size_t h = 0; h < originalBlockCount; ++h) {
        Block& header = f.blocks[h];
        const Terminator& t = header.term;
        // header 는 "c = i < N" 하나와 분기만 가져야 한다
        if (header.unrolled || header.code.size() != 1 || g.pred[h].size() != 2 ||
            t.kind != Terminator::Kind::Branch || !t.op.empty()) continue;
        const Instruction& test = header.code[0];
        if (test.kind != Instruction::Kind::Binary || (test.op != "<" && test.op != "<=") ||
            !test.a.isVar() || !test.b.constant || !t.a.isVar() || t.a.name != test.dest) continue;
        const string induction = test.a.name;
        if (induction == test.dest) continue;

        const size_t b = g.index.at(t.yes);
        Block& body = f.blocks[b];
        if (b == h || g.pred[b].size() != 1 || body.term.kind != Terminator::Kind::Jump ||
            body.term.yes != header.label || body.code.size() > maxBody) continue;

        // 본문에서 i 의 정의는 "i = i + s" 하나뿐
        int definitions = 0, otherUses = 0;
        size_t update = 0;
        int64_t step = 0;
        for (size_t k = 0; k < body.code.size(); ++k) {
            Instruction& i = body.code[k];
            const bool defines = i.dest == induction;
            if (defines) {
                ++definitions;
                update = k;
                if (i.kind == Instruction::Kind::Binary && i.op == "+") {
                    if (i.a.name == induction && !i.a.constant && i.b.constant) step = i.b.value;
                    else if (i.b.name == induction && !i.b.constant && i.a.constant) step = i.a.value;
                }
            }
            forEachUse(i, [&](Operand& o) { if (!defines && o.name == induction) ++otherUses; });
        }
        if (definitions != 1 || step <= 0) continue;

        // 진입 시점의 i 값은 상수 분석 결과에서 얻는다
        const size_t entry = g.pred[h][0] == b ? g.pred[h][1] : g.pred[h][0];
        if (!constants[entry]) continue;
        Constants atEntry = *constants[entry];
        for (const Instruction& i : f.blocks[entry].code) transferConstants(i, atEntry);
        const auto initial = atEntry.find(induction);
        if (initial == atEntry.end()) continue;

        const int64_t start = initial->second;
        const int64_t limit = static_cast<int64_t>(test.b.value) + (test.op == "<=");
        if (start >= limit) continue;
        const int64_t trips = (limit - start + step - 1) / step;
        if (start + trips * step > numeric_limits<int32_t>::max() ||
            step * factor > numeric_limits<int32_t>::max()) continue;

        const string headerLabel = header.label;
        const string bodyLabel = body.label;
        const string exitLabel = t.no;
        const size_t entryBlock = entry;
        const vector<Instruction> originalBody = body.code;
        if (entryBlock == h || exitLabel == bodyLabel) continue;

        // The false edge must leave the loop rather than re-enter its header.
        vector<bool> seen(f.blocks.size(), false);
        vector<size_t> work = {g.index.at(exitLabel)};
        seen[work[0]] = true;
        bool exitReachesHeader = false;
        while (!work.empty()) {
            const size_t current = work.back();
            work.pop_back();
            if (current == h) {
                exitReachesHeader = true;
                break;
            }
            for (size_t successor : g.succ[current]) {
                if (!seen[successor]) {
                    seen[successor] = true;
                    work.push_back(successor);
                }
            }
        }
        if (exitReachesHeader) continue;

        auto redirectEntry = [&](const string& target) {
            Terminator& term = f.blocks[entryBlock].term;
            if (term.yes == headerLabel) term.yes = target;
            if (term.no == headerLabel) term.no = target;
        };
        auto repeatedBody = [&](int64_t count) {
            vector<Instruction> result;
            result.reserve(originalBody.size() * static_cast<size_t>(count));
            for (int64_t n = 0; n < count; ++n) {
                result.insert(result.end(), originalBody.begin(), originalBody.end());
            }
            return result;
        };

        if (static_cast<size_t>(trips) <= maxFullUnrollInstructions / body.code.size()) {
            Block straightLine;
            straightLine.label = f.newLabel();
            straightLine.code = repeatedBody(trips);
            straightLine.term = jumpTo(exitLabel);
            redirectEntry(straightLine.label);
            header.unrolled = true;
            f.blocks.push_back(std::move(straightLine));
            changed = true;
            continue;
        }

        vector<Instruction> once = originalBody;
        const bool mergeUpdates = otherUses == 0;
        Instruction increment = once[update];
        if (mergeUpdates) once.erase(once.begin() + update);
        vector<Instruction> unrolled;
        for (int64_t n = 0; n < factor; ++n) unrolled.insert(unrolled.end(), once.begin(), once.end());
        if (mergeUpdates) {
            increment.a = {false, 0, induction};
            increment.b = Operand::literal(static_cast<int32_t>(step * factor));
            unrolled.push_back(increment);
        }
        body.code = std::move(unrolled);
        header.unrolled = true;
        const int64_t remainder = trips % factor;
        if (remainder != 0) {
            Block preheader;
            preheader.label = f.newLabel();
            preheader.code = repeatedBody(remainder);
            preheader.term = jumpTo(headerLabel);
            redirectEntry(preheader.label);
            f.blocks.push_back(std::move(preheader));
        }
        changed = true;
    }
    return changed;
}

// ────────────────────────────────── 드라이버 ────────────────────────────────

struct FunctionOptimizationStats {
    size_t inputBlocks = 0;
    size_t inputInstructions = 0;
    size_t fixedPointRounds = 0;
    bool reachedRoundLimit = false;
    map<string, size_t> changedPassRuns;
};

using OptimizationStats = map<string, FunctionOptimizationStats>;

static size_t instructionCount(const Function& f) {
    size_t count = 0;
    for (const Block& block : f.blocks) count += block.code.size();
    return count;
}

// 분기·출력·trap 이 없는 직선 함수 (재귀는 순서상 pure 가 될 수 없다)
static set<string> findPureFunctions(vector<Function>& functions, OptimizationStats& stats) {
    set<string> pure;
    for (Function& f : functions) {
        if (simplifyCfg(f)) ++stats[f.name].changedPassRuns["CFG simplification"];
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (const Function& f : functions) {
            if (pure.count(f.name)) continue;
            const Block& entry = f.blocks[0];
            if (entry.term.kind != Terminator::Kind::Return || !entry.term.hasValue) continue;
            const bool ok = all_of(entry.code.begin(), entry.code.end(), [&](const Instruction& i) {
                if (i.kind == Instruction::Kind::Param) return true;
                if (i.kind == Instruction::Kind::Call) return pure.count(i.callee) != 0;
                return speculable(i);
            });
            if (ok) { pure.insert(f.name); changed = true; }
        }
    }
    return pure;
}

static void runToFixedPoint(Function& f, const set<string>& pure,
                            FunctionOptimizationStats& stats) {
    constexpr int maxRounds = 200;  // 안전장치
    for (int round = 0; round < maxRounds; ++round) {
        ++stats.fixedPointRounds;
        bool changed = false;
        auto run = [&](const string& name, const auto& pass) {
            if (pass()) {
                ++stats.changedPassRuns[name];
                changed = true;
            }
        };
        run("CFG simplification", [&] { return simplifyCfg(f); });
        run("Constant folding", [&] { return foldConstants(f); });
        run("Strength reduction", [&] { return strengthReduceMultiplications(f); });
        run("CFG simplification", [&] { return simplifyCfg(f); });
        run("Copy propagation", [&] { return propagateCopies(f); });
        run("Common subexpression elimination", [&] { return localCse(f); });
        run("Copy propagation", [&] { return propagateCopies(f); });
        run("Dead code elimination", [&] { return eliminateDeadCode(f); });
        // coalesce 보다 먼저: temp 상태일 때 옮겨야 대상이 여러 번 대입되어도 hoist 된다
        while (hoistInvariants(f, pure)) {
            ++stats.changedPassRuns["Loop invariant code motion"];
            changed = true;
        }
        run("Copy coalescing", [&] { return coalesce(f); });
        if (!changed) break;
        if (round + 1 == maxRounds) stats.reachedRoundLimit = true;
    }
}

static void writeTac(vector<Function>& functions, ostream& out) {
    using K = Instruction::Kind;
    for (Function& f : functions) {
        // Exit 블록은 항상 마지막에 배치
        stable_partition(f.blocks.begin(), f.blocks.end(),
                         [](const Block& b) { return b.term.kind != Terminator::Kind::Exit; });

        set<string> taken, referenced;
        for (const Block& b : f.blocks) taken.insert(b.label);
        map<string, string> names;
        int next = 0;
        auto name = [&](const string& label) {
            if (label[0] != '#') return label;
            string& n = names[label];
            if (n.empty()) {
                do { n = "L" + to_string(++next); } while (taken.count(n));
                taken.insert(n);
            }
            return n;
        };

        vector<vector<string>> tails(f.blocks.size());
        for (size_t b = 0; b < f.blocks.size(); ++b) {
            const Terminator& t = f.blocks[b].term;
            const string following = b + 1 < f.blocks.size() ? f.blocks[b + 1].label : "";
            auto go = [&](const string& prefix, const string& label) {
                referenced.insert(label);
                tails[b].push_back(prefix + "goto " + name(label));
            };
            if (t.kind == Terminator::Kind::Return) {
                tails[b].push_back(t.hasValue ? "return " + t.a.text() : "return");
            } else if (t.kind == Terminator::Kind::Jump) {
                if (t.yes != following) go("", t.yes);
            } else if (t.kind == Terminator::Kind::Branch) {
                const string condition = t.op.empty() ? t.a.text() : t.a.text() + " " + t.op + " " + t.b.text();
                if (t.no == following) {
                    go("if " + condition + " ", t.yes);
                } else if (t.yes == following && t.op.empty()) {
                    go("ifFalse " + condition + " ", t.no);
                } else if (t.yes == following) {
                    static const map<string, string> negated = {
                        {"<", ">="}, {">=", "<"}, {">", "<="}, {"<=", ">"}, {"==", "!="}, {"!=", "=="}};
                    go("if " + t.a.text() + " " + negated.at(t.op) + " " + t.b.text() + " ", t.no);
                } else {
                    go("if " + condition + " ", t.yes);
                    go("", t.no);
                }
            }
        }

        out << f.header << '\n';
        for (size_t b = 0; b < f.blocks.size(); ++b) {
            const Block& block = f.blocks[b];
            if (referenced.count(block.label)) out << name(block.label) << ":\n";
            for (const Instruction& i : block.code) {
                out << '\t';
                switch (i.kind) {
                case K::Copy: out << i.dest << " = " << i.a.text(); break;
                case K::Unary: out << i.dest << " = " << i.op << ' ' << i.a.text(); break;
                case K::Binary: out << i.dest << " = " << i.a.text() << ' ' << i.op << ' ' << i.b.text(); break;
                case K::Param: out << "param " << i.a.text(); break;
                case K::Call:
                    if (!i.dest.empty()) out << i.dest << " = ";
                    out << "call " << i.callee << ", " << i.count;
                    break;
                case K::PrintI32: out << "print_i32 " << i.a.text(); break;
                case K::PrintBool: out << "print_bool " << i.a.text(); break;
                case K::ArrayCopy: out << i.dest << " = arraycopy " << i.a.text(); break;
                case K::NewArray:
                    out << i.dest << " = newarray " << i.op << ' ' << i.a.text();
                    break;
                case K::ArrayLoad:
                    out << i.dest << " = " << i.a.text() << '[' << i.b.text() << ']';
                    break;
                case K::ArrayStore:
                    out << i.a.text() << '[' << i.b.text() << "] = " << i.c.text();
                    break;
                case K::ArrayLength:
                    out << i.dest << " = arraylength " << i.a.text();
                    break;
                case K::ArrayFill:
                    out << "arrayfill " << i.a.text() << ' ' << i.b.text();
                    break;
                }
                out << '\n';
            }
            for (const string& line : tails[b]) out << '\t' << line << '\n';
        }
        out << "endfunc\n";
    }
}

static string instructionText(const Instruction& i) {
    using K = Instruction::Kind;
    ostringstream text;
    switch (i.kind) {
    case K::Copy: text << i.dest << " = " << i.a.text(); break;
    case K::Unary: text << i.dest << " = " << i.op << ' ' << i.a.text(); break;
    case K::Binary: text << i.dest << " = " << i.a.text() << ' ' << i.op << ' ' << i.b.text(); break;
    case K::Param: text << "param " << i.a.text(); break;
    case K::Call:
        if (!i.dest.empty()) text << i.dest << " = ";
        text << "call " << i.callee << ", " << i.count;
        break;
    case K::PrintI32: text << "print_i32 " << i.a.text(); break;
    case K::PrintBool: text << "print_bool " << i.a.text(); break;
    case K::ArrayCopy: text << i.dest << " = arraycopy " << i.a.text(); break;
    case K::NewArray: text << i.dest << " = newarray " << i.op << ' ' << i.a.text(); break;
    case K::ArrayLoad: text << i.dest << " = " << i.a.text() << '[' << i.b.text() << ']'; break;
    case K::ArrayStore: text << i.a.text() << '[' << i.b.text() << "] = " << i.c.text(); break;
    case K::ArrayLength: text << i.dest << " = arraylength " << i.a.text(); break;
    case K::ArrayFill: text << "arrayfill " << i.a.text() << ' ' << i.b.text(); break;
    }
    return text.str();
}

static string terminatorText(const Terminator& t) {
    using K = Terminator::Kind;
    switch (t.kind) {
    case K::Jump: return "goto " + t.yes;
    case K::Branch:
        return "branch " + t.a.text() +
            (t.op.empty() ? " != 0" : " " + t.op + " " + t.b.text());
    case K::Return: return t.hasValue ? "return " + t.a.text() : "return";
    case K::Exit: return "exit";
    }
    return "exit";
}

static string dotEscape(const string& text) {
    string escaped;
    for (char c : text) {
        if (c == '\\' || c == '"') escaped.push_back('\\');
        if (c == '\n') escaped += "\\n";
        else if (c != '\r') escaped.push_back(c);
    }
    return escaped;
}

static void writeCfg(const vector<Function>& functions, ostream& out) {
    out << "digraph CFG {\n"
        << "  rankdir=TB;\n"
        << "  node [shape=box,fontname=\"monospace\"];\n";

    for (size_t f = 0; f < functions.size(); ++f) {
        const Function& function = functions[f];
        const Graph graph(function);
        out << "  subgraph cluster_" << f << " {\n"
            << "    label=\"" << dotEscape(function.name) << "\";\n";
        for (size_t b = 0; b < function.blocks.size(); ++b) {
            const Block& block = function.blocks[b];
            ostringstream label;
            label << "B" << b << " (" << block.label << ')';
            for (const Instruction& instruction : block.code) {
                label << '\n' << instructionText(instruction);
            }
            label << '\n' << terminatorText(block.term);
            out << "    f" << f << "_b" << b << " [label=\""
                << dotEscape(label.str()) << "\"];\n";
        }
        out << "  }\n";

        for (size_t b = 0; b < function.blocks.size(); ++b) {
            const Terminator& term = function.blocks[b].term;
            auto edge = [&](const string& target, const string& label) {
                out << "  f" << f << "_b" << b << " -> f" << f << "_b"
                    << graph.index.at(target) << " [label=\"" << label << "\"];\n";
            };
            if (term.kind == Terminator::Kind::Jump) {
                edge(term.yes, "goto");
            } else if (term.kind == Terminator::Kind::Branch) {
                edge(term.yes, "true");
                edge(term.no, "false");
            }
        }
    }
    out << "}\n";
}

static void writeOptimizationLog(const vector<Function>& functions,
                                 const OptimizationStats& stats,
                                 const string& inputPath, const string& outputPath,
                                 ostream& out) {
    out << "Optimization report\n"
        << "Input TAC: " << inputPath << '\n'
        << "Optimized TAC: " << outputPath << '\n'
        << "Pass counts are changing pass invocations, not rewritten instruction counts.\n";
    for (const Function& function : functions) {
        const FunctionOptimizationStats& functionStats = stats.at(function.name);
        out << "\nFunction " << function.name << ":\n"
            << "  Blocks: " << functionStats.inputBlocks << " -> " << function.blocks.size() << '\n'
            << "  Instructions: " << functionStats.inputInstructions << " -> "
            << instructionCount(function) << '\n'
            << "  Fixed-point rounds: " << functionStats.fixedPointRounds << '\n';
        if (functionStats.changedPassRuns.empty()) {
            out << "  No optimization pass changed the function.\n";
        } else {
            out << "  Changed passes:\n";
            for (const auto& [pass, count] : functionStats.changedPassRuns) {
                out << "    " << pass << ": " << count << " invocation(s)\n";
            }
        }
        if (functionStats.reachedRoundLimit) {
            out << "  WARNING: fixed-point round limit reached.\n";
        }
    }
}

int main(int argc, char* argv[]) {
    if (argc < 3) {
        cerr << "Usage: " << argv[0]
             << " <input.tac> <output.tac> [--log <report.txt>] [--cfg <graph.dot>]\n";
        if (argc >= 2 && string(argv[1]) == "--ast") {
            cerr << "(--ast 모드는 제거됨: folding 은 TAC 단계에서 처리한다)\n";
        }
        return 1;
    }
    try {
        string logPath, cfgPath;
        for (int i = 3; i < argc; i += 2) {
            if (i + 1 >= argc) throw OptimizerError(-1, "missing path after " + string(argv[i]));
            const string option = argv[i];
            string* path = option == "--log" ? &logPath : option == "--cfg" ? &cfgPath : nullptr;
            if (path == nullptr) throw OptimizerError(-1, "unknown option: " + option);
            if (!path->empty()) throw OptimizerError(-1, "duplicate option: " + option);
            *path = argv[i + 1];
        }
        ifstream input(argv[1]);
        if (!input) throw OptimizerError(-1, "cannot open TAC input: " + string(argv[1]));
        vector<Function> functions = readTac(input);
        OptimizationStats stats;
        for (const Function& function : functions) {
            FunctionOptimizationStats& functionStats = stats[function.name];
            functionStats.inputBlocks = function.blocks.size();
            functionStats.inputInstructions = instructionCount(function);
        }
        const set<string> pure = findPureFunctions(functions, stats);
        for (Function& f : functions) {
            FunctionOptimizationStats& functionStats = stats.at(f.name);
            runToFixedPoint(f, pure, functionStats);
            if (unrollLoops(f)) {
                ++functionStats.changedPassRuns["Loop unrolling"];
                runToFixedPoint(f, pure, functionStats);
            }
        }
        ofstream output(argv[2], ios::out | ios::trunc);
        if (!output) throw OptimizerError(-1, "cannot open TAC output: " + string(argv[2]));
        writeTac(functions, output);
        output.flush();
        if (!output) throw OptimizerError(-1, "failed while writing optimized TAC");
        if (!logPath.empty()) {
            ofstream log(logPath, ios::out | ios::trunc);
            if (!log) throw OptimizerError(-1, "cannot open optimization log: " + logPath);
            writeOptimizationLog(functions, stats, argv[1], argv[2], log);
            log.flush();
            if (!log) throw OptimizerError(-1, "failed while writing optimization log: " + logPath);
        }
        if (!cfgPath.empty()) {
            ofstream cfg(cfgPath, ios::out | ios::trunc);
            if (!cfg) throw OptimizerError(-1, "cannot open CFG output: " + cfgPath);
            writeCfg(functions, cfg);
            cfg.flush();
            if (!cfg) throw OptimizerError(-1, "failed while writing CFG output: " + cfgPath);
        }
    } catch (const OptimizerError& error) {
        cerr << "Optimizer: ERROR at " << error.line << ": " << error.what() << '\n';
        return 1;
    } catch (const exception& error) {
        cerr << "Optimizer: " << error.what() << '\n';
        return 1;
    }
    return 0;
}