// TAC → JVM assembly (Krakatau, Jasmin 호환 문법)
//   JAgen <ast.json> <tac.tac> <log.log> <output.j>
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
#include <vector>

#include "json.hpp"

using json = nlohmann::json;
using namespace std;

class JAGenError : public runtime_error {
public:
    int line;  // TAC 줄 번호, 특정할 수 없으면 -1
    JAGenError(int sourceLine, const string& message)
        : runtime_error(message), line(sourceLine) {}
};

[[noreturn]] static void fail(const string& message, int line = -1) {
    throw JAGenError(line, message);
}

// ───────────────────────────────── TAC ──────────────────────────────────────

struct Operand {
    bool isConstant = false;
    int32_t constant = 0;
    string name;
};

struct Instruction {
    enum class Kind {
        Label, Copy, Unary, Binary, Goto, If, IfFalse, IfRel, Param, Call,
        Return, PrintI32, PrintBool, ArrayCopy, NewArray, ArrayLoad, ArrayStore,
        ArrayLength, ArrayFill
    };
    Kind kind = Kind::Return;
    int line = 0;
    string target;           // label 또는 함수 이름
    string dest;             // 없으면 빈 문자열
    string op;
    vector<Operand> operands;
    size_t count = 0;        // call 인자 수
};

struct Function {
    string name;
    int line = 0;
    vector<string> params;
    vector<Instruction> code;
    map<string, size_t> labels;
};

static bool identStart(char c) {
    return isalpha(static_cast<unsigned char>(c)) || c == '_' || c == '$';
}
static bool digit(char c) { return isdigit(static_cast<unsigned char>(c)); }
static bool identChar(char c) { return identStart(c) || digit(c); }

static vector<string> tokenize(const string& text, int line) {
    vector<string> tokens;
    size_t p = 0;
    while (p < text.size()) {
        const char c = text[p];
        if (isspace(static_cast<unsigned char>(c))) { ++p; continue; }
        if (c == '#') break;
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
            fail(string("unexpected character '") + c + "'", line);
        }
        tokens.push_back(text.substr(start, p - start));
    }
    return tokens;
}

static string identifier(const string& token, int line, const string& what) {
    if (token.empty() || !identStart(token[0]) ||
        !all_of(token.begin(), token.end(), identChar)) {
        fail(what + " must be a name, got '" + token + "'", line);
    }
    return token;
}

static Operand parseOperand(const string& token, int line) {
    if (!token.empty() && identStart(token[0])) {
        return {false, 0, identifier(token, line, "operand")};
    }
    try {
        size_t used = 0;
        const long long v = stoll(token, &used);
        if (used == token.size() && v >= numeric_limits<int32_t>::min() &&
            v <= numeric_limits<int32_t>::max()) {
            return {true, static_cast<int32_t>(v), {}};
        }
    } catch (const logic_error&) {
    }
    fail("invalid i32 operand: " + token, line);
}

static size_t parseCount(const string& token, int line) {
    if (token.empty() || token.size() > 3 || !all_of(token.begin(), token.end(), digit)) {
        fail("invalid argument count: " + token, line);
    }
    return stoul(token);
}

static bool isRelational(const string& op) {
    return op == "<" || op == "<=" || op == ">" || op == ">=" || op == "==" || op == "!=";
}

static bool isBinaryOperator(const string& op) {
    return op == "+" || op == "-" || op == "*" || op == "/" || op == "%" ||
           op == "&" || op == "^" || op == "|" || op == "<<" || op == ">>" ||
           isRelational(op);
}

static Instruction parseInstruction(const vector<string>& t, int line) {
    using K = Instruction::Kind;
    const size_t n = t.size();
    Instruction i;
    i.line = line;
    auto value = [&](const string& token) { i.operands.push_back(parseOperand(token, line)); };
    auto call = [&](const string& callee, const string& count) {
        i.kind = K::Call;
        i.target = identifier(callee, line, "function name");
        i.count = parseCount(count, line);
    };

    if (n == 2 && t[1] == ":") {
        i.kind = K::Label;
        i.target = identifier(t[0], line, "label");
        if (i.target[0] != 'L') fail("labels must start with 'L': " + i.target, line);
    } else if (n == 2 && t[0] == "goto") {
        i.kind = K::Goto;
        i.target = identifier(t[1], line, "label");
    } else if (n == 4 && (t[0] == "if" || t[0] == "ifFalse") && t[2] == "goto") {
        i.kind = t[0] == "if" ? K::If : K::IfFalse;
        value(t[1]);
        i.target = identifier(t[3], line, "label");
    } else if (n == 6 && t[0] == "if" && isRelational(t[2]) && t[4] == "goto") {
        i.kind = K::IfRel;
        i.op = t[2];
        value(t[1]);
        value(t[3]);
        i.target = identifier(t[5], line, "label");
    } else if (t[0] == "arrayfill" && n == 3) {
        i.kind = K::ArrayFill;
        value(t[1]);
        value(t[2]);
    } else if (n == 6 && t[1] == "[" && t[3] == "]" && t[4] == "=") {
        i.kind = K::ArrayStore;
        value(t[0]);
        value(t[2]);
        value(t[5]);
    } else if (n == 2 && (t[0] == "param" || t[0] == "print_i32" || t[0] == "print_bool")) {
        i.kind = t[0] == "param" ? K::Param : t[0] == "print_i32" ? K::PrintI32 : K::PrintBool;
        value(t[1]);
    } else if (n <= 2 && t[0] == "return") {
        i.kind = K::Return;
        if (n == 2) value(t[1]);
    } else if (n == 4 && t[0] == "call" && t[2] == ",") {
        call(t[1], t[3]);
    } else if (n >= 3 && t[1] == "=") {
        i.dest = identifier(t[0], line, "destination");
        if (n == 3) {
            i.kind = K::Copy;
            value(t[2]);
        } else if (n == 4 && (t[2] == "-" || t[2] == "!")) {
            i.kind = K::Unary;
            i.op = t[2];
            value(t[3]);
        } else if (n == 5 && isBinaryOperator(t[3])) {
            i.kind = K::Binary;
            i.op = t[3];
            value(t[2]);
            value(t[4]);
        } else if (n == 6 && t[2] == "call" && t[4] == ",") {
            call(t[3], t[5]);
        } else if (n == 4 && t[2] == "arraycopy") {
            i.kind = K::ArrayCopy;
            value(t[3]);
        } else if (n == 5 && t[2] == "newarray" &&
                   (t[3] == "i32" || t[3] == "bool")) {
            i.kind = K::NewArray;
            i.op = t[3];
            value(t[4]);
        } else if (n == 6 && t[3] == "[" && t[5] == "]") {
            i.kind = K::ArrayLoad;
            value(t[2]);
            value(t[4]);
        } else if (n == 4 && t[2] == "arraylength") {
            i.kind = K::ArrayLength;
            value(t[3]);
        } else {
            fail("unsupported TAC instruction", line);
        }
    } else {
        fail("unsupported TAC instruction", line);
    }
    return i;
}

static vector<Function> readTac(const string& path) {
    ifstream input(path);
    if (!input) fail("cannot open TAC input: " + path);

    vector<Function> functions;
    set<string> names;
    bool inside = false;
    string text;
    int line = 0;
    while (getline(input, text)) {
        ++line;
        const vector<string> t = tokenize(text, line);
        if (t.empty()) continue;

        if (!inside) {
            if (t.size() < 4 || t[0] != "func" || t[2] != "(" || t.back() != ")") {
                fail("expected: func name(p1, p2, ...)", line);
            }
            Function f;
            f.name = identifier(t[1], line, "function name");
            f.line = line;
            if (!names.insert(f.name).second) fail("duplicate function: " + f.name, line);
            const size_t inner = t.size() - 4;
            if (inner != 0 && inner % 2 == 0) fail("invalid function parameter list", line);
            set<string> seen;
            for (size_t k = 3; k + 1 < t.size(); k += 2) {
                if (k + 2 < t.size() && t[k + 1] != ",") fail("parameters must be separated by ','", line);
                const string p = identifier(t[k], line, "parameter");
                if (!seen.insert(p).second) fail("duplicate parameter: " + p, line);
                f.params.push_back(p);
            }
            functions.push_back(std::move(f));
            inside = true;
        } else if (t.size() == 1 && t[0] == "endfunc") {
            inside = false;
        } else if (t[0] == "func") {
            fail("missing endfunc for function " + functions.back().name, line);
        } else {
            Function& f = functions.back();
            Instruction i = parseInstruction(t, line);
            if (i.kind == Instruction::Kind::Label &&
                !f.labels.emplace(i.target, f.code.size()).second) {
                fail("duplicate label: " + i.target, line);
            }
            f.code.push_back(std::move(i));
        }
    }
    if (input.bad()) fail("failed while reading TAC input", line);
    if (inside) fail("missing endfunc for function " + functions.back().name, line);
    if (functions.empty()) fail("TAC input contains no functions", 0);
    return functions;
}

// ─────────────────────────────── 시그니처 ───────────────────────────────────

struct Signature {
    vector<string> params;
    string result = "V";

    string descriptor() const {
        string value = "(";
        for (const string& param : params) value += param;
        return value + ")" + result;
    }
};

static string jvmType(const json& type) {
    const string sourceType = type.get<string>();
    if (sourceType == "i32") return "I";
    if (sourceType == "bool") return "Z";
    if (sourceType.size() >= 5 && sourceType.front() == '[' && sourceType.back() == ']') {
        const size_t separator = sourceType.rfind(';');
        if (separator != string::npos) {
            const string elementType = sourceType.substr(1, separator - 1);
            if (elementType == "i32") return "[I";
            if (elementType == "bool") return "[Z";
        }
    }
    fail("unsupported type in AST: " + type.dump());
}

// tacgen 의 이름 변환 규칙과 동일해야 한다
static map<string, Signature> readSignatures(const json& ast, const vector<Function>& functions) {
    if (!ast.is_object() || ast.value("node", string()) != "Program" ||
        !ast.contains("functions") || !ast["functions"].is_array()) {
        fail("input JSON root must be a Program node with a functions array");
    }
    const json& declared = ast["functions"];
    if (declared.size() != functions.size()) fail("AST and TAC contain different numbers of functions");

    static const set<string> reserved = {"func", "endfunc", "goto", "if", "ifFalse", "param",
                                         "call", "return", "print_i32", "print_bool"};
    set<string> used;
    for (const json& d : declared) used.insert(d.at("name").get<string>());

    map<string, Signature> signatures;
    bool hasMain = false;
    for (size_t k = 0; k < declared.size(); ++k) {
        const json& d = declared[k];
        const string original = d.at("name").get<string>();
        string name = original;
        if (reserved.count(name)) {
            name = "fn_" + name;
            while (used.count(name) || reserved.count(name)) name.insert(name.begin(), '_');
            used.insert(name);
        }
        if (functions[k].name != name) fail("AST/TAC function order or name mismatch: " + original);

        Signature s;
        for (const json& p : d.at("params")) s.params.push_back(jvmType(p.at("type")));
        if (!d.at("returnType").is_null()) s.result = jvmType(d.at("returnType"));
        if (s.params.size() != functions[k].params.size()) {
            fail("AST/TAC parameter count mismatch for function " + original);
        }
        if (s.params.size() > 255) fail("too many parameters in function " + original);
        if (original == "main") {
            hasMain = true;
            if (!s.params.empty() || s.result != "V") fail("main must have no parameters and return no value");
        }
        signatures.emplace(name, std::move(s));
    }
    if (!hasMain) fail("AST has no main function");
    return signatures;
}

// ──────────────────────────────── 흐름 분석 ─────────────────────────────────

// code.size() 는 "endfunc 에 도달" 을 뜻한다
static vector<size_t> successors(const Function& f, size_t k) {
    using K = Instruction::Kind;
    const Instruction& i = f.code[k];
    if (i.kind == K::Return) return {};
    if (i.kind == K::Goto || i.kind == K::If || i.kind == K::IfFalse || i.kind == K::IfRel) {
        const auto target = f.labels.find(i.target);
        if (target == f.labels.end()) fail("undefined label: " + i.target, i.line);
        if (i.kind == K::Goto) return {target->second};
        return {target->second, k + 1};
    }
    return {k + 1};
}

// 각 명령 직전에 operand stack 에 쌓인 param 수. 값이 없으면 도달 불가.
static vector<optional<size_t>> pendingDepths(const Function& f, const map<string, Signature>& signatures) {
    using K = Instruction::Kind;
    vector<optional<size_t>> depth(f.code.size() + 1);
    depth[0] = 0;
    vector<size_t> work = {0};
    while (!work.empty()) {
        const size_t k = work.back();
        work.pop_back();
        if (k == f.code.size()) continue;
        const Instruction& i = f.code[k];
        size_t after = *depth[k];
        if (i.kind == K::Param) {
            ++after;
        } else if (i.kind == K::Call) {
            const auto callee = signatures.find(i.target);
            if (callee == signatures.end()) fail("undefined function: " + i.target, i.line);
            if (i.count != callee->second.params.size()) fail("wrong argument count for function " + i.target, i.line);
            if (i.count > after) fail("call has fewer pending param instructions", i.line);
            after -= i.count;
        } else if (i.kind == K::Return && after != 0) {
            fail("return with unconsumed param instructions", i.line);
        }
        for (size_t next : successors(f, k)) {
            if (!depth[next]) {
                depth[next] = after;
                work.push_back(next);
            } else if (*depth[next] != after) {
                fail("pending param count differs between control flow paths", i.line);
            }
        }
    }
    if (depth.back() && *depth.back() != 0) fail("function ends with unconsumed param instructions: " + f.name, f.line);
    return depth;
}

// 어떤 경로에서는 대입 전에 읽힐 수 있는 변수 (= 함수 입구에서 live).
// JVM verifier 는 이런 local 의 iload 를 거부하므로 0 으로 초기화해야 한다.
static set<string> liveAtEntry(const Function& f, const vector<optional<size_t>>& depth) {
    vector<set<string>> in(f.code.size() + 1);
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t k = f.code.size(); k-- > 0;) {
            if (!depth[k]) continue;
            set<string> live;
            for (size_t next : successors(f, k)) live.insert(in[next].begin(), in[next].end());
            const Instruction& i = f.code[k];
            if (!i.dest.empty()) live.erase(i.dest);
            for (const Operand& o : i.operands) {
                if (!o.isConstant) live.insert(o.name);
            }
            if (live != in[k]) {
                in[k] = std::move(live);
                changed = true;
            }
        }
    }
    return in[0];
}

// ──────────────────────────────── 코드 생성 ─────────────────────────────────

// access flag 와 같은 이름은 .method 줄에서 flag 로 읽히므로 따옴표로 감싼다
static string methodName(const string& name) {
    static const set<string> flags = {
        "public", "private", "protected", "static", "final", "super", "synchronized", "volatile",
        "bridge", "transient", "varargs", "native", "interface", "abstract", "strict", "strictfp",
        "synthetic", "annotation", "enum", "module", "mandated", "open", "transitive"};
    return flags.count(name) ? "\"" + name + "\"" : name;
}

class MethodEmitter {
    const Function& f;
    const map<string, Signature>& signatures;
    const string& className;
    ostream& out;
    map<string, size_t> slots;
    map<string, string> localTypes;
    size_t& labelCounter;
    size_t arrayCopyCounter = 0;

    void emit(const string& code) { out << '\t' << code << '\n'; }

    size_t slotOf(const string& name) {
        return slots.emplace(name, slots.size()).first->second;
    }

    void local(const string& opcode, const string& name) {
        const size_t slot = slotOf(name);
        if (slot > 65534) fail("JVM local variable slot limit exceeded in " + f.name);
        if (slot <= 3) emit(opcode + "_" + to_string(slot));
        else if (slot <= 255) emit(opcode + " " + to_string(slot));
        else emit("wide " + opcode + " " + to_string(slot));
    }

    bool isArrayLocal(const string& name) const {
        const auto type = localTypes.find(name);
        return type != localTypes.end() && !type->second.empty() && type->second.front() == '[';
    }

    string arrayDescriptor(const string& name) const {
        const auto type = localTypes.find(name);
        if (type == localTypes.end() || type->second.empty() || type->second.front() != '[') {
            fail("expected array local: " + name);
        }
        return type->second;
    }

    void loadLocal(const string& name) {
        local(isArrayLocal(name) ? "aload" : "iload", name);
    }

    void storeLocal(const string& name) {
        local(isArrayLocal(name) ? "astore" : "istore", name);
    }

    string newArrayCopyLocal() {
        string name;
        do {
            name = "$array_copy_" + to_string(++arrayCopyCounter);
        } while (slots.count(name));
        return name;
    }

    void copyArrayToLocal(const Operand& source, const string& destination,
                          const string& descriptor) {
        if (source.isConstant) fail("array copy source cannot be a constant", f.line);
        if (source.name == destination) return;
        loadLocal(source.name);
        emit("dup");
        emit("arraylength");
        emit("invokestatic java/util/Arrays/copyOf " +
             string(descriptor == "[I" ? "([II)[I" : "([ZI)[Z"));
        local("astore", destination);
    }

    void inferLocalTypes() {
        const Signature& signature = signatures.at(f.name);
        for (size_t k = 0; k < f.params.size(); ++k) {
            localTypes[f.params[k]] = signature.params[k];
        }
        bool changed;
        do {
            changed = false;
            for (const Instruction& i : f.code) {
                string inferred;
                if (i.kind == Instruction::Kind::NewArray) {
                    inferred = i.op == "i32" ? "[I" : "[Z";
                } else if (i.kind == Instruction::Kind::Call && !i.dest.empty()) {
                    inferred = signatures.at(i.target).result;
                } else if ((i.kind == Instruction::Kind::ArrayCopy ||
                            i.kind == Instruction::Kind::Copy) &&
                           !i.operands.empty() && !i.operands[0].isConstant) {
                    const auto source = localTypes.find(i.operands[0].name);
                    if (source != localTypes.end() && !source->second.empty() &&
                        source->second.front() == '[') {
                        inferred = source->second;
                    }
                }
                if (!inferred.empty() && inferred.front() == '[') {
                    const auto destination = localTypes.find(i.dest);
                    if (destination == localTypes.end() || destination->second != inferred) {
                        localTypes[i.dest] = inferred;
                        changed = true;
                    }
                }
            }
        } while (changed);
    }

    void constant(int32_t v) {
        if (v == -1) emit("iconst_m1");
        else if (v >= 0 && v <= 5) emit("iconst_" + to_string(v));
        else if (v >= -128 && v <= 127) emit("bipush " + to_string(v));
        else if (v >= -32768 && v <= 32767) emit("sipush " + to_string(v));
        else emit("ldc " + to_string(v));
    }

    void push(const Operand& o) {
        if (o.isConstant) constant(o.constant);
        else loadLocal(o.name);
    }

    static string compareOpcode(const string& op) {
        static const map<string, string> table = {
            {"<", "if_icmplt"}, {"<=", "if_icmple"}, {">", "if_icmpgt"},
            {">=", "if_icmpge"}, {"==", "if_icmpeq"}, {"!=", "if_icmpne"}};
        return table.at(op);
    }

    string freshLabel() {
        string label;
        do {
            label = "LJ" + to_string(++labelCounter);
        } while (f.labels.count(label));
        return label;
    }

    void binary(const Instruction& i) {
        push(i.operands[0]);
        push(i.operands[1]);
        if (isRelational(i.op)) {
            const string yes = freshLabel(), done = freshLabel();
            emit(compareOpcode(i.op) + " " + yes);
            emit("iconst_0");
            emit("goto " + done);
            out << yes << ":\n";
            emit("iconst_1");
            out << done << ":\n";
        } else {
            const string opcode = i.op == "+" ? "iadd" :
                                  i.op == "-" ? "isub" :
                                  i.op == "*" ? "imul" :
                                  i.op == "/" ? "idiv" :
                                  i.op == "%" ? "irem" :
                                  i.op == "&" ? "iand" :
                                  i.op == "|" ? "ior" :
                                  i.op == "^" ? "ixor" :
                                  i.op == "<<" ? "ishl" : "ishr";
            emit(opcode);
        }
        storeLocal(i.dest);
    }

    // param 은 값을 operand stack 에 남겨 두고, call 이 위에서부터 그대로 소비한다
    void instruction(const Instruction& i) {
        using K = Instruction::Kind;
        switch (i.kind) {
        case K::Label:
            out << i.target << ":\n";
            break;
        case K::Copy:
            if (isArrayLocal(i.dest)) {
                copyArrayToLocal(i.operands[0], i.dest, arrayDescriptor(i.dest));
            } else {
                push(i.operands[0]);
                storeLocal(i.dest);
            }
            break;
        case K::Unary:
            push(i.operands[0]);
            if (i.op == "-") {
                emit("ineg");
            } else {
                emit("iconst_1");
                emit("ixor");
            }
            storeLocal(i.dest);
            break;
        case K::Binary:
            binary(i);
            break;
        case K::Goto:
            emit("goto " + i.target);
            break;
        case K::If:
        case K::IfFalse:
            push(i.operands[0]);
            emit(string(i.kind == K::If ? "ifne " : "ifeq ") + i.target);
            break;
        case K::IfRel:
            push(i.operands[0]);
            push(i.operands[1]);
            emit(compareOpcode(i.op) + " " + i.target);
            break;
        case K::Param:
            if (!i.operands[0].isConstant && isArrayLocal(i.operands[0].name)) {
                const string descriptor = arrayDescriptor(i.operands[0].name);
                const string copy = newArrayCopyLocal();
                copyArrayToLocal(i.operands[0], copy, descriptor);
                local("aload", copy);
            } else {
                push(i.operands[0]);
            }
            break;
        case K::Call: {
            const Signature& callee = signatures.at(i.target);
            if (!i.dest.empty() && callee.result == "V") fail("void function used as a value: " + i.target, i.line);
            emit("invokestatic " + className + "/" + i.target + " " + callee.descriptor());
            if (!i.dest.empty()) storeLocal(i.dest);
            else if (callee.result != "V") emit("pop");
            break;
        }
        case K::Return: {
            const string& returnType = signatures.at(f.name).result;
            const bool isVoid = returnType == "V";
            if (i.operands.empty() != isVoid) {
                fail(isVoid ? "void function returns a value: " + f.name
                            : "non-void function returns no value: " + f.name, i.line);
            }
            if (isVoid) {
                emit("return");
            } else if (returnType.front() == '[') {
                const string copy = newArrayCopyLocal();
                copyArrayToLocal(i.operands[0], copy, returnType);
                local("aload", copy);
                emit("areturn");
            } else {
                push(i.operands[0]);
                emit("ireturn");
            }
            break;
        }
        case K::ArrayCopy:
            copyArrayToLocal(i.operands[0], i.dest, arrayDescriptor(i.dest));
            break;
        case K::NewArray:
            push(i.operands[0]);
            emit("newarray " + string(i.op == "i32" ? "int" : "boolean"));
            local("astore", i.dest);
            break;
        case K::ArrayLoad: {
            const string descriptor = arrayDescriptor(i.operands[0].name);
            push(i.operands[0]);
            push(i.operands[1]);
            emit(descriptor == "[I" ? "iaload" : "baload");
            storeLocal(i.dest);
            break;
        }
        case K::ArrayStore: {
            const string descriptor = arrayDescriptor(i.operands[0].name);
            push(i.operands[0]);
            push(i.operands[1]);
            push(i.operands[2]);
            emit(descriptor == "[I" ? "iastore" : "bastore");
            break;
        }
        case K::ArrayLength:
            push(i.operands[0]);
            emit("arraylength");
            storeLocal(i.dest);
            break;
        case K::ArrayFill: {
            const string descriptor = arrayDescriptor(i.operands[0].name);
            push(i.operands[0]);
            push(i.operands[1]);
            emit("invokestatic java/util/Arrays/fill " +
                 string(descriptor == "[I" ? "([II)V" : "([ZZ)V"));
            break;
        }
        case K::PrintI32:
        case K::PrintBool:
            emit("getstatic java/lang/System/out Ljava/io/PrintStream;");
            push(i.operands[0]);
            emit(string("invokevirtual java/io/PrintStream/println ") +
                 (i.kind == K::PrintI32 ? "(I)V" : "(Z)V"));
            break;
        }
    }

    // 이 명령을 실행하는 동안 필요한 최대 stack 높이
    size_t stackNeeded(const Instruction& i, size_t pending) const {
        using K = Instruction::Kind;
        switch (i.kind) {
        case K::Label:
        case K::Goto:
            return pending;
        case K::If:
        case K::IfFalse:
            return pending + 1;
        case K::Copy:
            return pending + (isArrayLocal(i.dest) ? 2 : 1);
        case K::Param:
            return pending + 2;
        case K::NewArray:
        case K::ArrayLength:
            return pending + 1;
        case K::ArrayLoad:
            return pending + 2;
        case K::ArrayStore:
            return pending + 3;
        case K::ArrayFill:
            return pending + 2;
        case K::ArrayCopy:
            return pending + 2;
        case K::Return:
            return pending + (i.operands.size() == 1 && !i.operands[0].isConstant &&
                              isArrayLocal(i.operands[0].name) ? 2 : i.operands.size());
        case K::Call:
            return max(pending, pending - i.count +
                                (signatures.at(i.target).result == "V" ? 0 : 1));
        default:
            return pending + 2;
        }
    }

public:
    MethodEmitter(const Function& function, const map<string, Signature>& sigs,
                  const string& owner, ostream& output, size_t& counter)
        : f(function), signatures(sigs), className(owner), out(output), labelCounter(counter) {}

    void run(ostream& file) {
        const Signature& signature = signatures.at(f.name);
        inferLocalTypes();
        const auto depth = pendingDepths(f, signatures);
        if (depth.back() && signature.result != "V") {
            fail("non-void function can reach endfunc without return: " + f.name, f.line);
        }

        for (const string& p : f.params) slotOf(p);
        for (const string& name : liveAtEntry(f, depth)) {
            if (!slots.count(name)) {
                if (isArrayLocal(name)) {
                    emit("aconst_null");
                    local("astore", name);
                } else {
                    emit("iconst_0");
                    local("istore", name);
                }
            }
        }

        size_t maxStack = 1;
        for (size_t k = 0; k < f.code.size(); ++k) {
            if (!depth[k]) continue;  // 도달 불가 코드는 내보내지 않는다
            maxStack = max(maxStack, stackNeeded(f.code[k], *depth[k]));
            instruction(f.code[k]);
        }
        if (depth.back()) emit("return");
        if (maxStack > 65535) fail("JVM operand stack limit exceeded in " + f.name);

        file << ".method public static " << methodName(f.name) << " : " << signature.descriptor() << '\n'
             << ".limit stack " << maxStack << '\n'
             << ".limit locals " << slots.size() << '\n'
             << static_cast<ostringstream&>(out).str()
             << ".end method\n\n";
    }
};

static string generate(const json& ast, const vector<Function>& functions, const string& className) {
    const auto signatures = readSignatures(ast, functions);
    ostringstream file;
    file << ".version 49 0\n"
         << ".class public " << className << '\n'
         << ".super java/lang/Object\n\n";
    size_t labelCounter = 0;
    for (const Function& f : functions) {
        ostringstream body;
        MethodEmitter(f, signatures, className, body, labelCounter).run(file);
    }
    file << ".method public static main : ([Ljava/lang/String;)V\n"
         << ".limit stack 0\n"
         << ".limit locals 1\n"
         << "\tinvokestatic " << className << "/main ()V\n"
         << "\treturn\n"
         << ".end method\n"
         << ".end class\n";
    return file.str();
}

static string classNameFrom(const string& outputPath) {
    string name = outputPath.substr(outputPath.find_last_of("/\\") + 1);
    name = name.substr(0, name.rfind('.'));
    if (name.empty() || !all_of(name.begin(), name.end(), identChar)) {
        fail("cannot derive a JVM class name from output path: " + outputPath);
    }
    return name;
}

int main(int argc, char* argv[]) {
    if (argc != 5) {
        cerr << "Usage: " << argv[0] << " <ast.json> <tac.tac> <log.log> <output.j>\n";
        return 1;
    }
    ofstream log(argv[3]);
    try {
        ifstream input(argv[1]);
        if (!input) fail("cannot open AST input: " + string(argv[1]));
        const json ast = json::parse(input);
        const string assembly = generate(ast, readTac(argv[2]), classNameFrom(argv[4]));

        ofstream output(argv[4], ios::out | ios::trunc);
        output << assembly;
        output.flush();
        if (!output) fail("failed to write output file: " + string(argv[4]));
        return 0;
    } catch (const JAGenError& error) {
        const string message = "ERROR at " + to_string(error.line) + ": " + error.what();
        log << message << '\n';
        cerr << "JVM assembly generator: " << message << '\n';
    } catch (const exception& error) {
        log << error.what() << '\n';
        cerr << "JVM assembly generator: " << error.what() << '\n';
    }
    return 1;
}