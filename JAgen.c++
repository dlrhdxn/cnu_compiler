#include <cctype>
#include <cstdint>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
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
    int tokenIndex;

    JAGenError(int line, const string& message)
        : runtime_error(message), tokenIndex(line) {}
};

struct Operand {
    bool isConstant = false;
    int32_t constant = 0;
    string name;
};

struct TACcode {
    enum class Kind {
        Label, Copy, Unary, Binary, Goto, If, IfFalse, IfRel, Param, Call,
        Return, PrintI32, PrintBool
    };

    Kind kind = Kind::Return;
    int line = 0;
    string name;
    string dest;
    string op;
    Operand first;
    Operand second;
    size_t count = 0;
    bool hasResult = false;
};

struct TACfunc {
    string name;
    vector<string> params;
    vector<TACcode> codes;
    vector<string> variables;
    set<string> variableSet;
    map<string, size_t> labels;

    void addVariable(const string& variable) {
        if (variableSet.insert(variable).second) {
            variables.push_back(variable);
        }
    }
};

class Reader {
    vector<TACfunc> funcs;

    static bool isName(const string& token) {
        if (token.empty() ||
            !(isalpha(static_cast<unsigned char>(token[0])) || token[0] == '_')) {
            return false;
        }
        for (char ch : token) {
            if (!(isalnum(static_cast<unsigned char>(ch)) || ch == '_')) {
                return false;
            }
        }
        return true;
    }

    [[noreturn]] static void fail(int line, const string& message) {
        throw JAGenError(line, message);
    }

    static vector<string> tokenize(const string& line, int lineNo) {
        vector<string> tokens;
        size_t pos = 0;
        while (pos < line.size()) {
            const unsigned char ch = static_cast<unsigned char>(line[pos]);
            if (isspace(ch)) {
                ++pos;
                continue;
            }
            if (line[pos] == '#') {
                break;
            }

            if (isdigit(ch) ||
                (line[pos] == '-' && pos + 1 < line.size() &&
                 isdigit(static_cast<unsigned char>(line[pos + 1])))) {
                const size_t start = pos++;
                while (pos < line.size() &&
                       isdigit(static_cast<unsigned char>(line[pos]))) {
                    ++pos;
                }
                tokens.push_back(line.substr(start, pos - start));
                continue;
            }

            if (isalpha(ch) || line[pos] == '_') {
                const size_t start = pos++;
                while (pos < line.size()) {
                    const unsigned char next =
                        static_cast<unsigned char>(line[pos]);
                    if (!(isalnum(next) || line[pos] == '_')) {
                        break;
                    }
                    ++pos;
                }
                tokens.push_back(line.substr(start, pos - start));
                continue;
            }

            if (pos + 1 < line.size()) {
                const string pair = line.substr(pos, 2);
                if (pair == "==" || pair == "!=" || pair == "<=" ||
                    pair == ">=") {
                    tokens.push_back(pair);
                    pos += 2;
                    continue;
                }
            }

            if (string("=+-*/<>!(),:").find(line[pos]) != string::npos) {
                tokens.emplace_back(1, line[pos++]);
                continue;
            }
            fail(lineNo, string("unexpected character '") + line[pos] + "'");
        }
        return tokens;
    }

    static string checkedName(const string& token, int line, const string& what) {
        if (!isName(token)) {
            fail(line, what + " must be a name, got '" + token + "'");
        }
        return token;
    }

    static Operand parseOperand(const string& token, int line) {
        Operand operand;
        size_t firstDigit = token[0] == '-' ? 1 : 0;
        const bool integer = firstDigit < token.size() &&
            all_of(token.begin() + static_cast<ptrdiff_t>(firstDigit),
                   token.end(), [](unsigned char ch) { return isdigit(ch); });
        if (!integer) {
            operand.name = checkedName(token, line, "operand");
            return operand;
        }

        try {
            const long long value = stoll(token);
            if (value < numeric_limits<int32_t>::min() ||
                value > numeric_limits<int32_t>::max()) {
                fail(line, "integer constant is outside the i32 range: " + token);
            }
            operand.isConstant = true;
            operand.constant = static_cast<int32_t>(value);
            return operand;
        } catch (const invalid_argument&) {
            fail(line, "invalid integer constant: " + token);
        } catch (const out_of_range&) {
            fail(line, "integer constant is outside the i32 range: " + token);
        }
    }

    static size_t parseCount(const string& token, int line) {
        if (token.empty() ||
            !all_of(token.begin(), token.end(),
                    [](unsigned char ch) { return isdigit(ch); })) {
            fail(line, "argument count must be a non-negative integer");
        }
        try {
            return stoull(token);
        } catch (const exception&) {
            fail(line, "argument count is too large");
        }
    }

    static bool isBinaryOp(const string& op) {
        return op == "+" || op == "-" || op == "*" || op == "/" ||
               op == "<" || op == "<=" || op == ">" || op == ">=" ||
               op == "==" || op == "!=";
    }

    static bool isRelOp(const string& op) {
        return op == "<" || op == "<=" || op == ">" || op == ">=" ||
               op == "==" || op == "!=";
    }

    static TACcode parseInstruction(const vector<string>& t, int line) {
        if (t.empty()) {
            fail(line, "empty TAC instruction");
        }

        TACcode code;
        code.line = line;
        if (t[0] == "goto") {
            if (t.size() != 2) fail(line, "expected: goto L");
            code.kind = TACcode::Kind::Goto;
            code.name = checkedName(t[1], line, "label");
        } else if (t[0] == "if" || t[0] == "ifFalse") {
            if (t.size() == 4 && t[2] == "goto") {
                code.kind = t[0] == "if" ? TACcode::Kind::If
                                         : TACcode::Kind::IfFalse;
                code.first = parseOperand(t[1], line);
                code.name = checkedName(t[3], line, "label");
            } else if (t[0] == "if" && t.size() == 6 &&
                       isRelOp(t[2]) && t[4] == "goto") {
                code.kind = TACcode::Kind::IfRel;
                code.first = parseOperand(t[1], line);
                code.op = t[2];
                code.second = parseOperand(t[3], line);
                code.name = checkedName(t[5], line, "label");
            } else {
                fail(line, "expected: if y goto L / ifFalse y goto L / "
                           "if y relop z goto L");
            }
        } else if (t[0] == "param") {
            if (t.size() != 2) fail(line, "expected: param y");
            code.kind = TACcode::Kind::Param;
            code.first = parseOperand(t[1], line);
        } else if (t[0] == "call") {
            if (t.size() != 4 || t[2] != ",") {
                fail(line, "expected: call f, n");
            }
            code.kind = TACcode::Kind::Call;
            code.name = checkedName(t[1], line, "function name");
            code.count = parseCount(t[3], line);
        } else if (t[0] == "return") {
            if (t.size() > 2) fail(line, "expected: return / return y");
            code.kind = TACcode::Kind::Return;
            code.hasResult = t.size() == 2;
            if (code.hasResult) code.first = parseOperand(t[1], line);
        } else if (t[0] == "print_i32" || t[0] == "print_bool") {
            if (t.size() != 2) fail(line, "expected: print_i32 y / print_bool y");
            code.kind = t[0] == "print_i32" ? TACcode::Kind::PrintI32
                                            : TACcode::Kind::PrintBool;
            code.first = parseOperand(t[1], line);
        } else if (t.size() >= 3 && t[1] == "=") {
            code.dest = checkedName(t[0], line, "destination");
            const size_t rhs = 2;
            if (t.size() == 3) {
                code.kind = TACcode::Kind::Copy;
                code.first = parseOperand(t[rhs], line);
            } else if (t.size() == 4 && (t[rhs] == "-" || t[rhs] == "!")) {
                code.kind = TACcode::Kind::Unary;
                code.op = t[rhs];
                code.first = parseOperand(t[rhs + 1], line);
            } else if (t.size() == 5 && isBinaryOp(t[rhs + 1])) {
                code.kind = TACcode::Kind::Binary;
                code.first = parseOperand(t[rhs], line);
                code.op = t[rhs + 1];
                code.second = parseOperand(t[rhs + 2], line);
            } else if (t.size() == 6 && t[rhs] == "call" &&
                       t[rhs + 2] == ",") {
                code.kind = TACcode::Kind::Call;
                code.hasResult = true;
                code.name = checkedName(t[rhs + 1], line, "function name");
                code.count = parseCount(t[rhs + 3], line);
            } else {
                fail(line, "not a TAC v1 instruction");
            }
        } else {
            fail(line, "not a TAC v1 instruction");
        }
        return code;
    }

    void read(istream& input) {
        TACfunc* current = nullptr;
        string lineText;
        int lineNo = 0;
        while (getline(input, lineText)) {
            ++lineNo;
            const vector<string> t = tokenize(lineText, lineNo);
            if (t.empty()) continue;

            if (current == nullptr) {
                if (t.size() < 4 || t[0] != "func" || t[2] != "(" ||
                    t.back() != ")") {
                    fail(lineNo, "expected: func name(p1, p2, ...)");
                }
                TACfunc function;
                function.name = checkedName(t[1], lineNo, "function name");
                if (t.size() > 4) {
                    if ((t.size() - 4) % 2 == 0) {
                        fail(lineNo, "invalid function parameter list");
                    }
                    for (size_t i = 3; i + 1 < t.size() - 1; i += 2) {
                        if (t[i + 1] != ",") {
                            fail(lineNo, "function parameters must be separated by ','");
                        }
                        const string param = checkedName(t[i], lineNo, "parameter");
                        if (function.variableSet.count(param) != 0) {
                            fail(lineNo, "duplicate parameter: " + param);
                        }
                        function.params.push_back(param);
                        function.addVariable(param);
                    }
                    const size_t last = t.size() - 2;
                    const string param = checkedName(t[last], lineNo, "parameter");
                    if (function.variableSet.count(param) != 0) {
                        fail(lineNo, "duplicate parameter: " + param);
                    }
                    function.params.push_back(param);
                    function.addVariable(param);
                }
                if (!funcs.empty() && funcs.back().name == function.name) {
                    fail(lineNo, "duplicate function: " + function.name);
                }
                for (const TACfunc& existing : funcs) {
                    if (existing.name == function.name) {
                        fail(lineNo, "duplicate function: " + function.name);
                    }
                }
                funcs.push_back(std::move(function));
                current = &funcs.back();
                continue;
            }

            if (t[0] == "func") {
                fail(lineNo, "missing endfunc for function " + current->name);
            }
            if (t.size() == 1 && t[0] == "endfunc") {
                current = nullptr;
                continue;
            }

            if (t.size() == 2 && t[1] == ":") {
                const string label = checkedName(t[0], lineNo, "label");
                if (label[0] != 'L') {
                    fail(lineNo, "JVM labels must start with 'L': " + label);
                }
                if (!current->labels.emplace(label, current->codes.size()).second) {
                    fail(lineNo, "duplicate label: " + label);
                }
                TACcode code;
                code.kind = TACcode::Kind::Label;
                code.name = label;
                code.line = lineNo;
                current->codes.push_back(code);
                continue;
            }

            TACcode code = parseInstruction(t, lineNo);
            if (!code.dest.empty()) current->addVariable(code.dest);
            if (!code.first.isConstant && !code.first.name.empty()) {
                current->addVariable(code.first.name);
            }
            if (!code.second.isConstant && !code.second.name.empty()) {
                current->addVariable(code.second.name);
            }
            current->codes.push_back(std::move(code));
        }

        if (!input.eof() && input.fail()) {
            fail(lineNo, "failed while reading TAC input");
        }
        if (current != nullptr) {
            fail(lineNo, "missing endfunc for function " + current->name);
        }
        if (funcs.empty()) {
            fail(0, "TAC input contains no functions");
        }
        validateReferences();
    }

    void validateReferences() const {
        map<string, const TACfunc*> byName;
        for (const TACfunc& function : funcs) {
            byName.emplace(function.name, &function);
        }
        for (const TACfunc& function : funcs) {
            for (const TACcode& code : function.codes) {
                if (code.kind == TACcode::Kind::Goto ||
                    code.kind == TACcode::Kind::If ||
                    code.kind == TACcode::Kind::IfFalse ||
                    code.kind == TACcode::Kind::IfRel) {
                    if (function.labels.count(code.name) == 0) {
                        fail(code.line, "undefined label: " + code.name);
                    }
                } else if (code.kind == TACcode::Kind::Call) {
                    const auto callee = byName.find(code.name);
                    if (callee == byName.end()) {
                        fail(code.line, "undefined function: " + code.name);
                    }
                    if (code.count != callee->second->params.size()) {
                        fail(code.line, "wrong argument count for function " + code.name);
                    }
                }
            }
        }
    }

public:
    explicit Reader(const string& path) {
        ifstream input(path);
        if (!input) {
            throw JAGenError(-1, "cannot open TAC input: " + path);
        }
        read(input);
    }

    const vector<TACfunc>& functions() const {
        return funcs;
    }
};

struct MethodSignature {
    string name;
    string descriptor;
    string returnType;
    size_t parameterCount = 0;
};

class JAGenerator {
    string className;
    const json& ast;
    Reader reader;
    ostringstream ass;
    map<string, MethodSignature> signatures;

    static bool isTacReserved(const string& name) {
        static const set<string> reserved = {
            "func", "endfunc", "goto", "if", "ifFalse", "param", "call",
            "return", "print_i32", "print_bool"
        };
        return reserved.count(name) != 0;
    }

    [[noreturn]] static void fail(const string& message, int line = -1) {
        throw JAGenError(line, message);
    }

    static string jvmType(const json& type) {
        if (!type.is_string()) {
            fail("function parameter/return type must be a string");
        }
        const string name = type.get<string>();
        if (name == "i32") return "I";
        if (name == "bool") return "Z";
        fail("unsupported JVM type: " + name);
    }

    void readSignatures() {
        if (!ast.is_object() || ast.value("node", string()) != "Program" ||
            !ast.contains("functions") || !ast["functions"].is_array()) {
            fail("input JSON root must be a Program node with a functions array");
        }

        const auto& astFunctions = ast["functions"];
        const auto& tacFunctions = reader.functions();
        if (astFunctions.size() != tacFunctions.size()) {
            fail("AST and TAC contain different numbers of functions");
        }

        set<string> usedNames;
        for (const json& function : astFunctions) {
            usedNames.insert(function.at("name").get<string>());
        }

        bool foundMain = false;
        for (size_t i = 0; i < astFunctions.size(); ++i) {
            const json& function = astFunctions[i];
            const string originalName = function.at("name").get<string>();
            string tacName = originalName;
            if (isTacReserved(tacName)) {
                tacName = "fn_" + tacName;
                while (usedNames.count(tacName) != 0 || isTacReserved(tacName)) {
                    tacName.insert(tacName.begin(), '_');
                }
                usedNames.insert(tacName);
            }
            if (tacFunctions[i].name != tacName) {
                fail("AST/TAC function order or name mismatch at function " +
                     originalName);
            }

            const json& params = function.at("params");
            if (!params.is_array() || params.size() != tacFunctions[i].params.size()) {
                fail("AST/TAC parameter count mismatch for function " + originalName);
            }
            string descriptor = "(";
            for (const json& param : params) {
                descriptor += jvmType(param.at("type"));
            }
            descriptor += ")";

            string returnType;
            const json& result = function.at("returnType");
            if (result.is_null()) {
                returnType = "V";
            } else {
                returnType = jvmType(result);
            }
            descriptor += returnType;

            if (originalName == "main") {
                foundMain = true;
                if (!params.empty() || returnType != "V") {
                    fail("main must have no parameters and return no value");
                }
            }
            if (params.size() > 255) {
                fail("a JVM method cannot have more than 255 parameter slots");
            }
            if (!signatures.emplace(tacName, MethodSignature{
                    tacName, descriptor, returnType, params.size()}).second) {
                fail("duplicate function signature: " + tacName);
            }
        }
        if (!foundMain) {
            fail("AST has no main function");
        }
        if (tacFunctions.front().name != "main") {
            const auto mainFunction = find_if(
                tacFunctions.begin(), tacFunctions.end(),
                [](const TACfunc& function) { return function.name == "main"; });
            if (mainFunction == tacFunctions.end()) fail("TAC has no main function");
        }
    }

    static void emitInteger(ostream& out, int32_t value) {
        if (value == -1) {
            out << "iconst_m1\n";
        } else if (value >= 0 && value <= 5) {
            out << "iconst_" << value << '\n';
        } else if (value >= numeric_limits<int8_t>::min() &&
                   value <= numeric_limits<int8_t>::max()) {
            out << "bipush " << value << '\n';
        } else if (value >= numeric_limits<int16_t>::min() &&
                   value <= numeric_limits<int16_t>::max()) {
            out << "sipush " << value << '\n';
        } else {
            out << "ldc " << value << '\n';
        }
    }

    static void emitLoad(ostream& out, size_t slot) {
        if (slot > 65534) fail("JVM local variable slot limit exceeded");
        if (slot <= 255) {
            out << "iload " << slot << '\n';
        } else {
            out << "wide iload " << slot << '\n';
        }
    }

    static void emitStore(ostream& out, size_t slot) {
        if (slot > 65534) fail("JVM local variable slot limit exceeded");
        if (slot <= 255) {
            out << "istore " << slot << '\n';
        } else {
            out << "wide istore " << slot << '\n';
        }
    }

    static void emitOperand(ostream& out, const Operand& operand,
                            const map<string, size_t>& slots) {
        if (operand.isConstant) {
            emitInteger(out, operand.constant);
            return;
        }
        const auto slot = slots.find(operand.name);
        if (slot == slots.end()) {
            fail("no JVM slot allocated for TAC variable " + operand.name);
        }
        emitLoad(out, slot->second);
    }

    static string compareOpcode(const string& op) {
        if (op == "<") return "if_icmplt";
        if (op == "<=") return "if_icmple";
        if (op == ">") return "if_icmpgt";
        if (op == ">=") return "if_icmpge";
        if (op == "==") return "if_icmpeq";
        if (op == "!=") return "if_icmpne";
        fail("unsupported comparison operator: " + op);
    }

    static string arithmeticOpcode(const string& op) {
        if (op == "+") return "iadd";
        if (op == "-") return "isub";
        if (op == "*") return "imul";
        if (op == "/") return "idiv";
        fail("unsupported arithmetic operator: " + op);
    }

    size_t maxPendingParams(const TACfunc& function) const {
        size_t pending = 0;
        size_t maximum = 0;
        for (const TACcode& code : function.codes) {
            if (code.kind == TACcode::Kind::Param) {
                maximum = max(maximum, ++pending);
            } else if (code.kind == TACcode::Kind::Call) {
                if (code.count > pending) {
                    fail("call has fewer pending param instructions", code.line);
                }
                pending -= code.count;
            }
        }
        if (pending != 0) {
            fail("function ends with unconsumed param instructions: " + function.name);
        }
        return maximum;
    }

    string newInternalLabel(const TACfunc& function, set<string>& used) const {
        static size_t counter = 0;
        string label;
        do {
            label = "LJACMP" + to_string(++counter);
        } while (used.count(label) != 0 || function.labels.count(label) != 0);
        used.insert(label);
        return label;
    }

    void emitFunction(const TACfunc& function) {
        const auto signatureIt = signatures.find(function.name);
        if (signatureIt == signatures.end()) {
            fail("no AST signature for TAC function " + function.name);
        }
        const MethodSignature& signature = signatureIt->second;
        if (function.params.size() != signature.parameterCount) {
            fail("TAC parameter count mismatch for function " + function.name);
        }

        map<string, size_t> slots;
        size_t nextSlot = 0;
        for (const string& param : function.params) {
            slots.emplace(param, nextSlot++);
        }
        for (const string& variable : function.variables) {
            if (slots.count(variable) == 0) {
                slots.emplace(variable, nextSlot++);
            }
        }
        const size_t spillBase = nextSlot;
        const size_t spillCount = maxPendingParams(function);
        if (spillBase + spillCount > 65535) {
            fail("JVM local variable slot limit exceeded in " + function.name);
        }

        size_t maxStack = 2;
        for (const TACcode& code : function.codes) {
            if (code.kind == TACcode::Kind::Call) {
                maxStack = max(maxStack, code.count);
            }
        }
        if (maxStack > 65535) fail("JVM operand stack limit exceeded");

        ass << ".method public static " << function.name << " : "
            << signature.descriptor << '\n'
            << ".limit stack " << maxStack << '\n'
            << ".limit locals " << (spillBase + spillCount) << '\n';

        set<string> usedLabels;
        for (const auto& label : function.labels) usedLabels.insert(label.first);
        vector<size_t> pendingSlots;

        for (const TACcode& code : function.codes) {
            switch (code.kind) {
            case TACcode::Kind::Label:
                ass << code.name << ":\n";
                break;
            case TACcode::Kind::Copy:
                emitOperand(ass, code.first, slots);
                emitStore(ass, slots.at(code.dest));
                break;
            case TACcode::Kind::Unary:
                if (code.op == "!") {
                    emitInteger(ass, 1);
                    emitOperand(ass, code.first, slots);
                    ass << "ixor\n";
                } else {
                    emitOperand(ass, code.first, slots);
                    ass << "ineg\n";
                }
                emitStore(ass, slots.at(code.dest));
                break;
            case TACcode::Kind::Binary:
                if (code.op == "+" || code.op == "-" || code.op == "*" ||
                    code.op == "/") {
                    emitOperand(ass, code.first, slots);
                    emitOperand(ass, code.second, slots);
                    ass << arithmeticOpcode(code.op) << '\n';
                } else {
                    const string trueLabel = newInternalLabel(function, usedLabels);
                    const string endLabel = newInternalLabel(function, usedLabels);
                    emitOperand(ass, code.first, slots);
                    emitOperand(ass, code.second, slots);
                    ass << compareOpcode(code.op) << ' ' << trueLabel << '\n';
                    ass << "iconst_0\n"
                        << "goto " << endLabel << '\n'
                        << trueLabel << ":\n"
                        << "iconst_1\n"
                        << endLabel << ":\n";
                }
                emitStore(ass, slots.at(code.dest));
                break;
            case TACcode::Kind::Goto:
                ass << "goto " << code.name << '\n';
                break;
            case TACcode::Kind::If:
            case TACcode::Kind::IfFalse:
                emitOperand(ass, code.first, slots);
                ass << (code.kind == TACcode::Kind::If ? "ifne " : "ifeq ")
                    << code.name << '\n';
                break;
            case TACcode::Kind::IfRel:
                emitOperand(ass, code.first, slots);
                emitOperand(ass, code.second, slots);
                ass << compareOpcode(code.op) << ' ' << code.name << '\n';
                break;
            case TACcode::Kind::Param: {
                const size_t slot = spillBase + pendingSlots.size();
                emitOperand(ass, code.first, slots);
                emitStore(ass, slot);
                pendingSlots.push_back(slot);
                break;
            }
            case TACcode::Kind::Call: {
                const MethodSignature& callee = signatures.at(code.name);
                if (code.count != callee.parameterCount) {
                    fail("wrong argument count for function " + code.name, code.line);
                }
                if (code.count > pendingSlots.size()) {
                    fail("call has fewer pending param instructions", code.line);
                }
                if (code.hasResult && callee.returnType == "V") {
                    fail("call result does not match return type of " + code.name,
                         code.line);
                }
                const size_t first = pendingSlots.size() - code.count;
                for (size_t i = first; i < pendingSlots.size(); ++i) {
                    emitLoad(ass, pendingSlots[i]);
                }
                ass << "invokestatic " << className << '/' << code.name << ' '
                    << callee.descriptor << '\n';
                pendingSlots.resize(first);
                if (code.hasResult) {
                    emitStore(ass, slots.at(code.dest));
                } else if (callee.returnType != "V") {
                    ass << "pop\n";
                }
                break;
            }
            case TACcode::Kind::Return:
                if (code.hasResult) {
                    if (signature.returnType == "V") {
                        fail("void function returns a value", code.line);
                    }
                    emitOperand(ass, code.first, slots);
                    ass << "ireturn\n";
                } else {
                    if (signature.returnType != "V") {
                        fail("non-void function returns no value", code.line);
                    }
                    ass << "return\n";
                }
                break;
            case TACcode::Kind::PrintI32:
            case TACcode::Kind::PrintBool:
                ass << "getstatic java/lang/System/out Ljava/io/PrintStream;\n";
                emitOperand(ass, code.first, slots);
                ass << "invokevirtual java/io/PrintStream/println "
                    << (code.kind == TACcode::Kind::PrintI32 ? "(I)V" : "(Z)V")
                    << '\n';
                break;
            }
        }

        if (!pendingSlots.empty()) {
            fail("function ends with unconsumed param instructions: " + function.name);
        }
        if (signature.returnType == "V") {
            ass << "return\n";
        }
        ass << ".end method\n\n";
    }

    void emitLauncher() {
        ass << ".method public static main : ([Ljava/lang/String;)V\n"
            << ".limit stack 0\n"
            << ".limit locals 1\n"
            << "invokestatic " << className << "/main ()V\n"
            << "return\n"
            << ".end method\n"
            << ".end class\n";
    }

public:
    JAGenerator(const json& ast, const string& tacPath, const string& outputPath)
        : className(outputPath), ast(ast), reader(tacPath) {
        const size_t slash = className.find_last_of("/\\");
        if (slash != string::npos) className.erase(0, slash + 1);
        const size_t dot = className.rfind('.');
        if (dot != string::npos) className.erase(dot);
        if (className.empty()) {
            fail("cannot derive JVM class name from output path: " + outputPath);
        }
    }

    void process() {
        readSignatures();
        ass << ".version 49 0\n"
            << ".class public " << className << '\n'
            << ".super java/lang/Object\n\n";
        for (const TACfunc& function : reader.functions()) {
            emitFunction(function);
        }
        emitLauncher();
    }

    string getass() const {
        return ass.str();
    }
};

int main(int argc, char* argv[]) {
    if (argc != 5) {
        cerr << "Usage: " << argv[0]
             << " <ast.json> <tac.tac> <log.log> <output.j>\n";
        return 1;
    }

    ofstream logf(argv[3]);
    try {
        ifstream input(argv[1]);
        if (!input) {
            throw JAGenError(-1, "cannot open AST input: " + string(argv[1]));
        }
        const json ast = json::parse(input);
        JAGenerator generator(ast, argv[2], argv[4]);
        generator.process();

        ofstream output(argv[4], ios::out | ios::trunc);
        if (!output) {
            throw JAGenError(-1, "cannot open output file: " + string(argv[4]));
        }
        output << generator.getass();
        output.flush();
        if (!output) {
            throw JAGenError(-1, "failed to write output file: " + string(argv[4]));
        }
        return 0;
    } catch (const JAGenError& error) {
        const string message = "ERROR at " + to_string(error.tokenIndex) +
                               ": " + error.what();
        if (logf) logf << message << '\n';
        cerr << "JVM assembly generator: " << message << '\n';
    } catch (const exception& error) {
        if (logf) logf << error.what() << '\n';
        cerr << "JVM assembly generator: " << error.what() << '\n';
    }
    return 1;
}
