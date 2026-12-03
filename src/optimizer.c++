#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace std;

class OptimizerError : public runtime_error {
public:
    int line;

    OptimizerError(int sourceLine, const string& message)
        : runtime_error(message), line(sourceLine) {}
};

struct Operand {
    bool constant = false;
    int32_t value = 0;
    string name;
};

struct Instruction {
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

struct BasicBlock {
    size_t start = 0;
    size_t end = 0;
    string label;
    vector<size_t> predecessors;
    vector<size_t> successors;
};

struct Function {
    string header;
    string name;
    vector<string> params;
    vector<Instruction> instructions;
};

static vector<string> tokenize(const string& text, int line) {
    vector<string> tokens;
    size_t position = 0;
    while (position < text.size()) {
        const unsigned char ch = static_cast<unsigned char>(text[position]);
        if (isspace(ch)) {
            ++position;
            continue;
        }

        const size_t start = position;
        if (isalpha(ch) || text[position] == '_') {
            ++position;
            while (position < text.size()) {
                const unsigned char next =
                    static_cast<unsigned char>(text[position]);
                if (!isalnum(next) && text[position] != '_') {
                    break;
                }
                ++position;
            }
        } else if (isdigit(ch) ||
                   (text[position] == '-' && position + 1 < text.size() &&
                    isdigit(static_cast<unsigned char>(text[position + 1])))) {
            ++position;
            while (position < text.size() &&
                   isdigit(static_cast<unsigned char>(text[position]))) {
                ++position;
            }
        } else if (position + 1 < text.size() &&
                   (text.compare(position, 2, "<=") == 0 ||
                    text.compare(position, 2, ">=") == 0 ||
                    text.compare(position, 2, "==") == 0 ||
                    text.compare(position, 2, "!=") == 0)) {
            position += 2;
        } else if (string("=+-*/<>!(),:").find(text[position]) !=
                   string::npos) {
            ++position;
        } else {
            throw OptimizerError(
                line, string("unexpected character '") + text[position] + "'");
        }
        tokens.push_back(text.substr(start, position - start));
    }
    return tokens;
}

static string checkedName(const string& name, int line, const string& what) {
    if (name.empty() ||
        !(isalpha(static_cast<unsigned char>(name[0])) || name[0] == '_')) {
        throw OptimizerError(line, what + " must be an identifier");
    }
    for (char ch : name) {
        if (!isalnum(static_cast<unsigned char>(ch)) && ch != '_') {
            throw OptimizerError(line, what + " must be an identifier");
        }
    }
    return name;
}

static Operand parseOperand(const string& token, int line) {
    Operand result;
    size_t firstDigit = !token.empty() && token[0] == '-' ? 1 : 0;
    const bool integer = firstDigit < token.size() &&
        all_of(token.begin() + static_cast<ptrdiff_t>(firstDigit),
               token.end(), [](unsigned char ch) { return isdigit(ch); });
    if (!integer) {
        result.name = checkedName(token, line, "operand");
        return result;
    }

    try {
        const long long value = stoll(token);
        if (value < numeric_limits<int32_t>::min() ||
            value > numeric_limits<int32_t>::max()) {
            throw OptimizerError(line, "integer operand is outside i32 range");
        }
        result.constant = true;
        result.value = static_cast<int32_t>(value);
        return result;
    } catch (const invalid_argument&) {
        throw OptimizerError(line, "invalid integer operand");
    } catch (const out_of_range&) {
        throw OptimizerError(line, "integer operand is outside i32 range");
    }
}

static bool isBinaryOperator(const string& op) {
    return op == "+" || op == "-" || op == "*" || op == "/" ||
           op == "<" || op == "<=" || op == ">" || op == ">=" ||
           op == "==" || op == "!=";
}

static bool isRelationalOperator(const string& op) {
    return op == "<" || op == "<=" || op == ">" || op == ">=" ||
           op == "==" || op == "!=";
}

static size_t parseCount(const string& text, int line) {
    if (text.empty() ||
        !all_of(text.begin(), text.end(),
                [](unsigned char ch) { return isdigit(ch); })) {
        throw OptimizerError(line, "invalid call argument count");
    }
    try {
        return stoull(text);
    } catch (const exception&) {
        throw OptimizerError(line, "call argument count is too large");
    }
}

static Instruction parseInstruction(const string& text, int line) {
    const vector<string> tokens = tokenize(text, line);
    if (tokens.empty()) {
        throw OptimizerError(line, "empty TAC instruction");
    }

    Instruction result;
    result.line = line;
    if (tokens.size() == 2 && tokens[1] == ":") {
        result.kind = Instruction::Kind::Label;
        result.name = checkedName(tokens[0], line, "label");
        if (result.name[0] != 'L') {
            throw OptimizerError(line, "labels must start with 'L'");
        }
    } else if (tokens[0] == "goto" && tokens.size() == 2) {
        result.kind = Instruction::Kind::Goto;
        result.name = checkedName(tokens[1], line, "label");
    } else if ((tokens[0] == "if" || tokens[0] == "ifFalse") &&
               tokens.size() == 4 && tokens[2] == "goto") {
        result.kind = tokens[0] == "if" ? Instruction::Kind::If
                                        : Instruction::Kind::IfFalse;
        result.first = parseOperand(tokens[1], line);
        result.name = checkedName(tokens[3], line, "label");
    } else if (tokens[0] == "if" && tokens.size() == 6 &&
               isRelationalOperator(tokens[2]) && tokens[4] == "goto") {
        result.kind = Instruction::Kind::IfRel;
        result.first = parseOperand(tokens[1], line);
        result.op = tokens[2];
        result.second = parseOperand(tokens[3], line);
        result.name = checkedName(tokens[5], line, "label");
    } else if (tokens[0] == "param" && tokens.size() == 2) {
        result.kind = Instruction::Kind::Param;
        result.first = parseOperand(tokens[1], line);
    } else if (tokens[0] == "call" && tokens.size() == 4 &&
               tokens[2] == ",") {
        result.kind = Instruction::Kind::Call;
        result.name = checkedName(tokens[1], line, "function name");
        result.count = parseCount(tokens[3], line);
    } else if (tokens[0] == "return" &&
               (tokens.size() == 1 || tokens.size() == 2)) {
        result.kind = Instruction::Kind::Return;
        result.hasResult = tokens.size() == 2;
        if (result.hasResult) {
            result.first = parseOperand(tokens[1], line);
        }
    } else if ((tokens[0] == "print_i32" ||
                tokens[0] == "print_bool") &&
               tokens.size() == 2) {
        result.kind = tokens[0] == "print_i32" ? Instruction::Kind::PrintI32
                                               : Instruction::Kind::PrintBool;
        result.first = parseOperand(tokens[1], line);
    } else if (tokens.size() >= 3 && tokens[1] == "=") {
        result.dest = checkedName(tokens[0], line, "destination");
        if (tokens.size() == 3) {
            result.kind = Instruction::Kind::Copy;
            result.first = parseOperand(tokens[2], line);
        } else if (tokens.size() == 4 &&
                   (tokens[2] == "-" || tokens[2] == "!")) {
            result.kind = Instruction::Kind::Unary;
            result.op = tokens[2];
            result.first = parseOperand(tokens[3], line);
        } else if (tokens.size() == 5 && isBinaryOperator(tokens[3])) {
            result.kind = Instruction::Kind::Binary;
            result.first = parseOperand(tokens[2], line);
            result.op = tokens[3];
            result.second = parseOperand(tokens[4], line);
        } else if (tokens.size() == 6 && tokens[2] == "call" &&
                   tokens[4] == ",") {
            result.kind = Instruction::Kind::Call;
            result.hasResult = true;
            result.name = checkedName(tokens[3], line, "function name");
            result.count = parseCount(tokens[5], line);
        } else {
            throw OptimizerError(line, "unsupported TAC instruction");
        }
    } else {
        throw OptimizerError(line, "unsupported TAC instruction");
    }
    return result;
}

static vector<Function> readTac(istream& input) {
    vector<Function> functions;
    set<string> functionNames;
    Function* current = nullptr;
    string text;
    int line = 0;
    while (getline(input, text)) {
        ++line;
        const vector<string> tokens = tokenize(text, line);
        if (tokens.empty()) {
            continue;
        }

        if (current == nullptr) {
            if (tokens.size() < 4 || tokens[0] != "func" ||
                tokens[2] != "(" || tokens.back() != ")") {
                throw OptimizerError(line, "expected function header");
            }
            Function function;
            function.header = text;
            function.name = checkedName(tokens[1], line, "function name");
            if (!functionNames.insert(function.name).second) {
                throw OptimizerError(line, "duplicate function: " + function.name);
            }
            if (tokens.size() > 4) {
                if ((tokens.size() - 4) % 2 == 0) {
                    throw OptimizerError(line, "invalid function parameter list");
                }
                set<string> parameterNames;
                for (size_t i = 3; i + 1 < tokens.size() - 1; i += 2) {
                    if (tokens[i + 1] != ",") {
                        throw OptimizerError(
                            line, "function parameters must be separated by ','");
                    }
                    const string parameter =
                        checkedName(tokens[i], line, "parameter");
                    if (!parameterNames.insert(parameter).second) {
                        throw OptimizerError(line, "duplicate parameter: " + parameter);
                    }
                    function.params.push_back(parameter);
                }
                const string lastParameter =
                    checkedName(tokens[tokens.size() - 2], line, "parameter");
                if (!parameterNames.insert(lastParameter).second) {
                    throw OptimizerError(
                        line, "duplicate parameter: " + lastParameter);
                }
                function.params.push_back(lastParameter);
            }
            functions.push_back(std::move(function));
            current = &functions.back();
            continue;
        }

        if (tokens[0] == "endfunc" && tokens.size() == 1) {
            current = nullptr;
            continue;
        }
        if (tokens[0] == "func") {
            throw OptimizerError(line, "missing endfunc");
        }
        current->instructions.push_back(parseInstruction(text, line));
    }
    if (!input.eof() && input.fail()) {
        throw OptimizerError(line, "failed to read TAC input");
    }
    if (current != nullptr) {
        throw OptimizerError(line, "missing endfunc");
    }
    if (functions.empty()) {
        throw OptimizerError(0, "TAC input contains no functions");
    }

    map<string, const Function*> functionsByName;
    for (const Function& function : functions) {
        functionsByName.emplace(function.name, &function);
    }
    for (const Function& function : functions) {
        for (const Instruction& instruction : function.instructions) {
            if (instruction.kind != Instruction::Kind::Call) {
                continue;
            }
            const auto callee = functionsByName.find(instruction.name);
            if (callee == functionsByName.end()) {
                throw OptimizerError(
                    instruction.line, "undefined function: " + instruction.name);
            }
            if (instruction.count != callee->second->params.size()) {
                throw OptimizerError(
                    instruction.line,
                    "wrong argument count for function " + instruction.name);
            }
        }
    }
    return functions;
}

static bool isTerminator(const Instruction& instruction) {
    return instruction.kind == Instruction::Kind::Goto ||
           instruction.kind == Instruction::Kind::If ||
           instruction.kind == Instruction::Kind::IfFalse ||
           instruction.kind == Instruction::Kind::IfRel ||
           instruction.kind == Instruction::Kind::Return;
}

static vector<BasicBlock> buildCfg(const Function& function) {
    const vector<Instruction>& instructions = function.instructions;
    if (instructions.empty()) {
        return {};
    }

    set<size_t> leaders = {0};
    map<string, size_t> labelInstructions;
    for (size_t i = 0; i < instructions.size(); ++i) {
        const Instruction& instruction = instructions[i];
        if (instruction.kind == Instruction::Kind::Label &&
            !instruction.name.empty()) {
            if (!labelInstructions.emplace(instruction.name, i).second) {
                throw OptimizerError(instruction.line,
                                     "duplicate label: " + instruction.name);
            }
            leaders.insert(i);
        }
        if (isTerminator(instruction) && i + 1 < instructions.size()) {
            leaders.insert(i + 1);
        }
    }
    for (const Instruction& instruction : instructions) {
        if (instruction.kind == Instruction::Kind::Goto ||
            instruction.kind == Instruction::Kind::If ||
            instruction.kind == Instruction::Kind::IfFalse ||
            instruction.kind == Instruction::Kind::IfRel) {
            const auto target = labelInstructions.find(instruction.name);
            if (target == labelInstructions.end()) {
                throw OptimizerError(instruction.line,
                                     "undefined label: " + instruction.name);
            }
            leaders.insert(target->second);
        }
    }

    vector<size_t> starts(leaders.begin(), leaders.end());
    vector<BasicBlock> blocks;
    map<string, size_t> labelToBlock;
    for (size_t i = 0; i < starts.size(); ++i) {
        BasicBlock block;
        block.start = starts[i];
        block.end = i + 1 < starts.size() ? starts[i + 1]
                                           : instructions.size();
        if (instructions[block.start].kind == Instruction::Kind::Label) {
            block.label = instructions[block.start].name;
            ++block.start;
        }
        const size_t blockIndex = blocks.size();
        if (!block.label.empty()) {
            labelToBlock.emplace(block.label, blockIndex);
        }
        blocks.push_back(std::move(block));
    }

    auto addEdge = [&](size_t from, size_t to) {
        auto& successors = blocks[from].successors;
        if (find(successors.begin(), successors.end(), to) == successors.end()) {
            successors.push_back(to);
            blocks[to].predecessors.push_back(from);
        }
    };

    for (size_t i = 0; i < blocks.size(); ++i) {
        const BasicBlock& block = blocks[i];
        const Instruction* last = block.start < block.end
            ? &instructions[block.end - 1]
            : nullptr;
        if (last == nullptr) {
            if (i + 1 < blocks.size()) {
                addEdge(i, i + 1);
            }
            continue;
        }

        if (last->kind == Instruction::Kind::Goto) {
            addEdge(i, labelToBlock.at(last->name));
        } else if (last->kind == Instruction::Kind::If ||
                   last->kind == Instruction::Kind::IfFalse ||
                   last->kind == Instruction::Kind::IfRel) {
            addEdge(i, labelToBlock.at(last->name));
            if (i + 1 < blocks.size()) {
                addEdge(i, i + 1);
            }
        } else if (last->kind != Instruction::Kind::Return &&
                   i + 1 < blocks.size()) {
            addEdge(i, i + 1);
        }
    }
    return blocks;
}

static set<size_t> reachableBlocks(const vector<BasicBlock>& blocks) {
    set<size_t> reachable;
    if (blocks.empty()) {
        return reachable;
    }
    queue<size_t> worklist;
    worklist.push(0);
    reachable.insert(0);
    while (!worklist.empty()) {
        const size_t block = worklist.front();
        worklist.pop();
        for (size_t successor : blocks[block].successors) {
            if (reachable.insert(successor).second) {
                worklist.push(successor);
            }
        }
    }
    return reachable;
}

static bool removeUnreachableBlocks(Function& function) {
    const vector<BasicBlock> blocks = buildCfg(function);
    const set<size_t> reachable = reachableBlocks(blocks);
    if (reachable.size() == blocks.size()) {
        return false;
    }

    vector<Instruction> instructions;
    for (size_t block = 0; block < blocks.size(); ++block) {
        if (!reachable.count(block)) {
            continue;
        }
        const BasicBlock& basicBlock = blocks[block];
        if (!basicBlock.label.empty()) {
            Instruction label;
            label.kind = Instruction::Kind::Label;
            label.name = basicBlock.label;
            instructions.push_back(std::move(label));
        }
        for (size_t i = basicBlock.start; i < basicBlock.end; ++i) {
            instructions.push_back(function.instructions[i]);
        }
    }
    function.instructions = std::move(instructions);
    return true;
}

static bool simplifyControlFlow(Function& function) {
    vector<bool> redundantBranch(function.instructions.size(), false);
    set<string> referencedLabels;

    for (size_t i = 0; i < function.instructions.size(); ++i) {
        const Instruction& instruction = function.instructions[i];
        if (instruction.kind != Instruction::Kind::Goto &&
            instruction.kind != Instruction::Kind::If &&
            instruction.kind != Instruction::Kind::IfFalse &&
            instruction.kind != Instruction::Kind::IfRel) {
            continue;
        }
        if (i + 1 < function.instructions.size() &&
            function.instructions[i + 1].kind == Instruction::Kind::Label &&
            function.instructions[i + 1].name == instruction.name) {
            redundantBranch[i] = true;
        } else {
            referencedLabels.insert(instruction.name);
        }
    }

    vector<Instruction> simplified;
    simplified.reserve(function.instructions.size());
    for (size_t i = 0; i < function.instructions.size(); ++i) {
        const Instruction& instruction = function.instructions[i];
        if (redundantBranch[i] ||
            (instruction.kind == Instruction::Kind::Label &&
             (instruction.name.empty() ||
              !referencedLabels.count(instruction.name)))) {
            continue;
        }
        simplified.push_back(instruction);
    }
    if (simplified.size() == function.instructions.size()) {
        return false;
    }
    function.instructions = std::move(simplified);
    return true;
}

using ConstantState = map<string, int32_t>;

static int32_t wrapI32(int64_t value) {
    const int64_t modulus = int64_t{1} << 32;
    value %= modulus;
    if (value < 0) {
        value += modulus;
    }
    if (value > numeric_limits<int32_t>::max()) {
        value -= modulus;
    }
    return static_cast<int32_t>(value);
}

static bool evaluateUnary(const string& op, int32_t value, int32_t& result) {
    if (op == "-") {
        result = wrapI32(-static_cast<int64_t>(value));
        return true;
    }
    if (op == "!") {
        result = value == 0 ? 1 : 0;
        return true;
    }
    return false;
}

static bool evaluateBinary(
    const string& op,
    int32_t left,
    int32_t right,
    int32_t& result
) {
    if (op == "+") result = wrapI32(static_cast<int64_t>(left) + right);
    else if (op == "-") result = wrapI32(static_cast<int64_t>(left) - right);
    else if (op == "*") result = wrapI32(static_cast<int64_t>(left) * right);
    else if (op == "/") {
        if (right == 0) return false;
        if (left == numeric_limits<int32_t>::min() && right == -1) {
            result = numeric_limits<int32_t>::min();
        } else {
            result = left / right;
        }
    } else if (op == "<") result = left < right;
    else if (op == "<=") result = left <= right;
    else if (op == ">") result = left > right;
    else if (op == ">=") result = left >= right;
    else if (op == "==") result = left == right;
    else if (op == "!=") result = left != right;
    else return false;
    return true;
}

static Operand resolveOperand(
    const Operand& operand,
    const ConstantState& state
) {
    if (operand.constant) {
        return operand;
    }
    const auto value = state.find(operand.name);
    if (value == state.end()) {
        return operand;
    }
    Operand resolved;
    resolved.constant = true;
    resolved.value = value->second;
    return resolved;
}

static void transferInstruction(
    const Instruction& instruction,
    ConstantState& state
) {
    if (instruction.dest.empty()) {
        return;
    }
    const Operand first = resolveOperand(instruction.first, state);
    if (instruction.kind == Instruction::Kind::Copy) {
        if (first.constant) state[instruction.dest] = first.value;
        else state.erase(instruction.dest);
    } else if (instruction.kind == Instruction::Kind::Unary) {
        int32_t value;
        if (first.constant && evaluateUnary(instruction.op, first.value, value)) {
            state[instruction.dest] = value;
        } else {
            state.erase(instruction.dest);
        }
    } else if (instruction.kind == Instruction::Kind::Binary) {
        const Operand second = resolveOperand(instruction.second, state);
        int32_t value;
        if (first.constant && second.constant &&
            evaluateBinary(instruction.op, first.value, second.value, value)) {
            state[instruction.dest] = value;
        } else {
            state.erase(instruction.dest);
        }
    } else {
        state.erase(instruction.dest);
    }
}

static ConstantState meetConstants(
    const vector<BasicBlock>& blocks,
    const vector<ConstantState>& outgoing,
    size_t block
) {
    ConstantState result;
    if (block == 0 || blocks[block].predecessors.empty()) {
        return result;
    }

    bool firstPredecessor = true;
    for (size_t predecessor : blocks[block].predecessors) {
        if (firstPredecessor) {
            result = outgoing[predecessor];
            firstPredecessor = false;
            continue;
        }
        for (auto it = result.begin(); it != result.end();) {
            const auto other = outgoing[predecessor].find(it->first);
            if (other == outgoing[predecessor].end() ||
                other->second != it->second) {
                it = result.erase(it);
            } else {
                ++it;
            }
        }
    }
    return result;
}

static Operand rewriteOperand(
    Operand& operand,
    const ConstantState& state,
    bool& changed
) {
    Operand resolved = resolveOperand(operand, state);
    if (resolved.constant && !operand.constant) {
        operand = resolved;
        changed = true;
    }
    return operand;
}

static bool sameOperand(const Operand& left, const Operand& right) {
    if (left.constant != right.constant) return false;
    return left.constant ? left.value == right.value : left.name == right.name;
}

static void replaceWithCopy(Instruction& instruction, Operand value) {
    instruction.kind = Instruction::Kind::Copy;
    instruction.first = std::move(value);
    instruction.second = {};
    instruction.op.clear();
    instruction.name.clear();
    instruction.count = 0;
    instruction.hasResult = false;
}

static bool simplifyBinary(Instruction& instruction) {
    const Operand& left = instruction.first;
    const Operand& right = instruction.second;
    const string& op = instruction.op;

    if (sameOperand(left, right)) {
        if (op == "-") {
            replaceWithCopy(instruction, Operand{true, 0, {}});
            return true;
        }
        if (op == "==") {
            replaceWithCopy(instruction, Operand{true, 1, {}});
            return true;
        }
        if (op == "!=" || op == "<" || op == ">") {
            replaceWithCopy(instruction, Operand{true, 0, {}});
            return true;
        }
        if (op == "<=" || op == ">=") {
            replaceWithCopy(instruction, Operand{true, 1, {}});
            return true;
        }
    }

    if (op == "+") {
        if (right.constant && right.value == 0) {
            replaceWithCopy(instruction, left);
            return true;
        }
        if (left.constant && left.value == 0) {
            replaceWithCopy(instruction, right);
            return true;
        }
    } else if (op == "-") {
        if (right.constant && right.value == 0) {
            replaceWithCopy(instruction, left);
            return true;
        }
    } else if (op == "*") {
        if ((left.constant && left.value == 0) ||
            (right.constant && right.value == 0)) {
            replaceWithCopy(instruction, Operand{true, 0, {}});
            return true;
        }
        if (right.constant && right.value == 1) {
            replaceWithCopy(instruction, left);
            return true;
        }
        if (left.constant && left.value == 1) {
            replaceWithCopy(instruction, right);
            return true;
        }
    } else if (op == "/" && right.constant && right.value == 1) {
        replaceWithCopy(instruction, left);
        return true;
    }
    return false;
}

static bool rewriteBlock(
    Function& function,
    const BasicBlock& block,
    ConstantState state
) {
    bool changed = false;
    for (size_t i = block.start; i < block.end; ++i) {
        Instruction& instruction = function.instructions[i];
        rewriteOperand(instruction.first, state, changed);
        rewriteOperand(instruction.second, state, changed);

        if (instruction.kind == Instruction::Kind::Copy &&
            !instruction.first.constant &&
            instruction.first.name == instruction.dest) {
            instruction.kind = Instruction::Kind::Label;
            instruction.dest.clear();
            instruction.first = {};
            instruction.second = {};
            instruction.name.clear();
            instruction.op.clear();
            changed = true;
        } else if (instruction.kind == Instruction::Kind::Unary &&
            instruction.first.constant) {
            int32_t value;
            if (evaluateUnary(instruction.op, instruction.first.value, value)) {
                instruction.kind = Instruction::Kind::Copy;
                instruction.first.constant = true;
                instruction.first.value = value;
                instruction.first.name.clear();
                instruction.op.clear();
                changed = true;
            }
        } else if (instruction.kind == Instruction::Kind::Binary) {
            changed |= simplifyBinary(instruction);
            if (instruction.kind == Instruction::Kind::Binary &&
                instruction.first.constant && instruction.second.constant) {
                int32_t value;
                if (evaluateBinary(instruction.op, instruction.first.value,
                                   instruction.second.value, value)) {
                    replaceWithCopy(instruction, Operand{true, value, {}});
                    changed = true;
                }
            }
        }

        if (instruction.kind == Instruction::Kind::If &&
            instruction.first.constant) {
            if (instruction.first.value != 0) {
                instruction.kind = Instruction::Kind::Goto;
            } else {
                instruction.kind = Instruction::Kind::Label;
                instruction.name.clear();
            }
            changed = true;
        } else if (instruction.kind == Instruction::Kind::IfFalse &&
                   instruction.first.constant) {
            if (instruction.first.value == 0) {
                instruction.kind = Instruction::Kind::Goto;
            } else {
                instruction.kind = Instruction::Kind::Label;
                instruction.name.clear();
            }
            changed = true;
        } else if (instruction.kind == Instruction::Kind::IfRel &&
                   sameOperand(instruction.first, instruction.second)) {
            const string& op = instruction.op;
            const bool condition = op == "==" || op == "<=" || op == ">=";
            instruction.kind = condition ? Instruction::Kind::Goto
                                         : Instruction::Kind::Label;
            if (!condition) instruction.name.clear();
            instruction.first = {};
            instruction.second = {};
            instruction.op.clear();
            changed = true;
        } else if (instruction.kind == Instruction::Kind::IfRel &&
                   instruction.first.constant &&
                   instruction.second.constant) {
            int32_t condition;
            if (evaluateBinary(instruction.op, instruction.first.value,
                               instruction.second.value, condition)) {
                if (condition != 0) {
                    instruction.kind = Instruction::Kind::Goto;
                } else {
                    instruction.kind = Instruction::Kind::Label;
                    instruction.name.clear();
                }
                instruction.first = {};
                instruction.second = {};
                instruction.op.clear();
                changed = true;
            }
        }

        transferInstruction(instruction, state);
    }
    return changed;
}

static bool propagateConstants(Function& function) {
    bool anyChange = false;
    for (;;) {
        const vector<BasicBlock> blocks = buildCfg(function);
        if (blocks.empty()) {
            break;
        }
        vector<ConstantState> incoming(blocks.size());
        vector<ConstantState> outgoing(blocks.size());
        bool dataflowChanged;
        do {
            dataflowChanged = false;
            for (size_t block = 0; block < blocks.size(); ++block) {
                ConstantState in = meetConstants(blocks, outgoing, block);
                ConstantState out = in;
                for (size_t i = blocks[block].start;
                     i < blocks[block].end;
                     ++i) {
                    transferInstruction(function.instructions[i], out);
                }
                if (in != incoming[block] || out != outgoing[block]) {
                    incoming[block] = std::move(in);
                    outgoing[block] = std::move(out);
                    dataflowChanged = true;
                }
            }
        } while (dataflowChanged);

        bool rewriteChanged = false;
        for (size_t block = 0; block < blocks.size(); ++block) {
            rewriteChanged |= rewriteBlock(function, blocks[block],
                                           incoming[block]);
        }
        anyChange |= rewriteChanged;
        if (!rewriteChanged) {
            break;
        }
    }
    return anyChange;
}

static Operand resolveCopy(
    Operand operand,
    const map<string, Operand>& copies
) {
    set<string> visited;
    while (!operand.constant && copies.count(operand.name) &&
           visited.insert(operand.name).second) {
        operand = copies.at(operand.name);
    }
    return operand;
}

static bool propagateCopies(Function& function) {
    bool changed = false;
    for (const BasicBlock& block : buildCfg(function)) {
        map<string, Operand> copies;
        for (size_t i = block.start; i < block.end; ++i) {
            Instruction& instruction = function.instructions[i];
            Operand first = resolveCopy(instruction.first, copies);
            Operand second = resolveCopy(instruction.second, copies);
            if (first.constant != instruction.first.constant ||
                first.value != instruction.first.value ||
                first.name != instruction.first.name) {
                instruction.first = first;
                changed = true;
            }
            if (second.constant != instruction.second.constant ||
                second.value != instruction.second.value ||
                second.name != instruction.second.name) {
                instruction.second = second;
                changed = true;
            }

            if (!instruction.dest.empty()) {
                for (auto it = copies.begin(); it != copies.end();) {
                    if (!it->second.constant &&
                        it->second.name == instruction.dest) {
                        it = copies.erase(it);
                    } else {
                        ++it;
                    }
                }
                copies.erase(instruction.dest);
                if (instruction.kind == Instruction::Kind::Copy) {
                    copies[instruction.dest] = instruction.first;
                }
            }
        }
    }
    return changed;
}

static bool isTemporary(const string& name) {
    if (name.size() < 2 || name[0] != 't') {
        return false;
    }
    return all_of(name.begin() + 1, name.end(),
                  [](unsigned char ch) { return isdigit(ch); });
}

static vector<set<size_t>> calculateDominators(
    const vector<BasicBlock>& blocks
) {
    vector<set<size_t>> dominators(blocks.size());
    if (blocks.empty()) {
        return dominators;
    }
    set<size_t> all;
    for (size_t i = 0; i < blocks.size(); ++i) {
        all.insert(i);
    }
    dominators[0].insert(0);
    for (size_t i = 1; i < blocks.size(); ++i) {
        dominators[i] = all;
    }

    bool changed;
    do {
        changed = false;
        for (size_t block = 1; block < blocks.size(); ++block) {
            set<size_t> next = all;
            if (blocks[block].predecessors.empty()) {
                next.clear();
            } else {
                for (size_t predecessor : blocks[block].predecessors) {
                    set<size_t> intersection;
                    set_intersection(next.begin(), next.end(),
                                     dominators[predecessor].begin(),
                                     dominators[predecessor].end(),
                                     inserter(intersection, intersection.end()));
                    next = std::move(intersection);
                }
            }
            next.insert(block);
            if (next != dominators[block]) {
                dominators[block] = std::move(next);
                changed = true;
            }
        }
    } while (changed);
    return dominators;
}

static bool isPureAssignment(const Instruction& instruction);

static bool loopInvariantCodeMotion(Function& function) {
    const vector<BasicBlock> blocks = buildCfg(function);
    if (blocks.size() < 2) {
        return false;
    }
    const vector<set<size_t>> dominators = calculateDominators(blocks);
    const set<string> parameters(function.params.begin(), function.params.end());

    for (size_t tail = 0; tail < blocks.size(); ++tail) {
        for (size_t header : blocks[tail].successors) {
            if (!dominators[tail].count(header)) {
                continue;
            }

            set<size_t> loop = {header, tail};
            vector<size_t> worklist;
            if (tail != header) {
                worklist.push_back(tail);
            }
            while (!worklist.empty()) {
                const size_t current = worklist.back();
                worklist.pop_back();
                for (size_t predecessor : blocks[current].predecessors) {
                    if (loop.insert(predecessor).second &&
                        predecessor != header) {
                        worklist.push_back(predecessor);
                    }
                }
            }

            vector<size_t> outsidePredecessors;
            for (size_t predecessor : blocks[header].predecessors) {
                if (!loop.count(predecessor)) {
                    outsidePredecessors.push_back(predecessor);
                }
            }
            if (outsidePredecessors.size() != 1) {
                continue;
            }
            const size_t preheader = outsidePredecessors.front();
            if (preheader + 1 != header || blocks[header].label.empty()) {
                continue;
            }
            const BasicBlock& preheaderBlock = blocks[preheader];
            if (preheaderBlock.start < preheaderBlock.end) {
                const Instruction& last =
                    function.instructions[preheaderBlock.end - 1];
                if (last.kind == Instruction::Kind::Goto ||
                    ((last.kind == Instruction::Kind::If ||
                      last.kind == Instruction::Kind::IfFalse ||
                      last.kind == Instruction::Kind::IfRel) &&
                     last.name == blocks[header].label)) {
                    continue;
                }
            }

            set<string> loopDefinitions;
            map<string, vector<pair<size_t, size_t>>> definitions;
            for (size_t block = 0; block < blocks.size(); ++block) {
                for (size_t i = blocks[block].start;
                     i < blocks[block].end;
                     ++i) {
                    const string& dest = function.instructions[i].dest;
                    if (!dest.empty()) {
                        definitions[dest].push_back({block, i});
                        if (loop.count(block)) {
                            loopDefinitions.insert(dest);
                        }
                    }
                }
            }

            auto invariantOperand = [&](const Operand& operand,
                                        const set<string>& invariants) {
                if (operand.constant || invariants.count(operand.name)) {
                    return true;
                }
                if (loopDefinitions.count(operand.name)) {
                    return false;
                }
                if (parameters.count(operand.name)) {
                    return true;
                }
                const auto found = definitions.find(operand.name);
                if (found == definitions.end() || found->second.size() != 1) {
                    return false;
                }
                const auto [definitionBlock, definitionIndex] =
                    found->second.front();
                if (!dominators[preheader].count(definitionBlock)) {
                    return false;
                }
                return definitionBlock != preheader ||
                       definitionIndex < preheaderBlock.end;
            };

            set<string> invariants;
            vector<pair<size_t, Instruction>> hoisted;
            bool progress;
            do {
                progress = false;
                for (size_t block : loop) {
                    for (size_t i = blocks[block].start;
                         i < blocks[block].end;
                         ++i) {
                        const Instruction& instruction = function.instructions[i];
                        if (!isTemporary(instruction.dest) ||
                            invariants.count(instruction.dest) ||
                            !isPureAssignment(instruction)) {
                            continue;
                        }
                        if (!invariantOperand(instruction.first, invariants) ||
                            (instruction.kind == Instruction::Kind::Binary &&
                             !invariantOperand(instruction.second, invariants))) {
                            continue;
                        }
                        invariants.insert(instruction.dest);
                        hoisted.push_back({i, instruction});
                        progress = true;
                    }
                }
            } while (progress);

            if (hoisted.empty()) {
                continue;
            }

            set<size_t> removed;
            vector<Instruction> moved;
            for (const auto& [index, instruction] : hoisted) {
                removed.insert(index);
                moved.push_back(instruction);
            }
            vector<Instruction> rewritten;
            rewritten.reserve(function.instructions.size());
            const size_t headerLabelIndex = blocks[header].start - 1;
            for (size_t i = 0; i < function.instructions.size(); ++i) {
                if (i == headerLabelIndex) {
                    rewritten.insert(rewritten.end(), moved.begin(), moved.end());
                }
                if (!removed.count(i)) {
                    rewritten.push_back(std::move(function.instructions[i]));
                }
            }
            function.instructions = std::move(rewritten);
            return true;
        }
    }
    return false;
}

struct SsaValue {
    enum class Kind { Unknown, Constant, Overdefined, Copy, Unary, Binary, Phi };
    Kind kind = Kind::Unknown;
    int32_t constant = 0;
    string op;
    bool firstConstant = false;
    int32_t firstLiteral = 0;
    size_t firstVersion = numeric_limits<size_t>::max();
    bool secondConstant = false;
    int32_t secondLiteral = 0;
    size_t secondVersion = numeric_limits<size_t>::max();
    vector<size_t> inputs;
};

struct LatticeValue {
    enum class Kind { Unknown, Constant, Overdefined };
    Kind kind = Kind::Unknown;
    int32_t constant = 0;

    bool operator==(const LatticeValue& other) const {
        return kind == other.kind &&
               (kind != Kind::Constant || constant == other.constant);
    }
};

static bool ssaConstantPropagation(Function& function) {
    const vector<BasicBlock> blocks = buildCfg(function);
    if (blocks.empty()) {
        return false;
    }

    set<string> variables(function.params.begin(), function.params.end());
    for (const Instruction& instruction : function.instructions) {
        if (!instruction.dest.empty()) variables.insert(instruction.dest);
        if (!instruction.first.constant && !instruction.first.name.empty()) {
            variables.insert(instruction.first.name);
        }
        if (!instruction.second.constant && !instruction.second.name.empty()) {
            variables.insert(instruction.second.name);
        }
    }

    vector<SsaValue> values;
    auto newValue = [&](SsaValue value) {
        values.push_back(std::move(value));
        return values.size() - 1;
    };

    map<string, size_t> parameterVersions;
    for (const string& parameter : function.params) {
        SsaValue value;
        value.kind = SsaValue::Kind::Overdefined;
        parameterVersions[parameter] = newValue(std::move(value));
    }

    vector<size_t> definitionVersions(
        function.instructions.size(), numeric_limits<size_t>::max());
    for (size_t i = 0; i < function.instructions.size(); ++i) {
        if (!function.instructions[i].dest.empty()) {
            definitionVersions[i] = newValue(SsaValue{});
        }
    }

    map<pair<size_t, string>, size_t> phiVersions;
    for (size_t block = 0; block < blocks.size(); ++block) {
        if (blocks[block].predecessors.size() < 2 &&
            !(block == 0 && !blocks[block].predecessors.empty())) {
            continue;
        }
        for (const string& variable : variables) {
            SsaValue phi;
            phi.kind = SsaValue::Kind::Phi;
            phiVersions[{block, variable}] = newValue(std::move(phi));
        }
    }

    using VersionState = map<string, size_t>;
    vector<VersionState> incoming(blocks.size());
    vector<VersionState> outgoing(blocks.size());
    vector<size_t> firstUse(function.instructions.size(),
                            numeric_limits<size_t>::max());
    vector<size_t> secondUse(function.instructions.size(),
                             numeric_limits<size_t>::max());

    auto versionOf = [](const Operand& operand, const VersionState& state) {
        if (operand.constant) {
            return numeric_limits<size_t>::max();
        }
        const auto found = state.find(operand.name);
        return found == state.end() ? numeric_limits<size_t>::max()
                                    : found->second;
    };

    bool changed;
    do {
        changed = false;
        for (size_t block = 0; block < blocks.size(); ++block) {
            VersionState in;
            if (block == 0) {
                in = parameterVersions;
            }
            if (!blocks[block].predecessors.empty()) {
                for (const string& variable : variables) {
                    if (block == 0 && !phiVersions.count({block, variable})) {
                        continue;
                    }
                    if (phiVersions.count({block, variable})) {
                        in[variable] = phiVersions.at({block, variable});
                        continue;
                    }
                    const auto first =
                        outgoing[blocks[block].predecessors.front()].find(variable);
                    if (first == outgoing[blocks[block].predecessors.front()].end()) {
                        continue;
                    }
                    bool same = true;
                    for (size_t predecessor : blocks[block].predecessors) {
                        const auto found = outgoing[predecessor].find(variable);
                        if (found == outgoing[predecessor].end() ||
                            found->second != first->second) {
                            same = false;
                            break;
                        }
                    }
                    if (same) {
                        in[variable] = first->second;
                    }
                }
            }

            VersionState out = in;
            for (size_t i = blocks[block].start; i < blocks[block].end; ++i) {
                const Instruction& instruction = function.instructions[i];
                firstUse[i] = versionOf(instruction.first, out);
                secondUse[i] = versionOf(instruction.second, out);
                if (!instruction.dest.empty()) {
                    out[instruction.dest] = definitionVersions[i];
                }
            }
            if (in != incoming[block] || out != outgoing[block]) {
                incoming[block] = std::move(in);
                outgoing[block] = std::move(out);
                changed = true;
            }
        }
    } while (changed);

    for (size_t block = 0; block < blocks.size(); ++block) {
        for (const string& variable : variables) {
            const auto phi = phiVersions.find({block, variable});
            if (phi == phiVersions.end()) {
                continue;
            }
            SsaValue& value = values[phi->second];
            value.inputs.clear();
            if (block == 0) {
                const auto initial = parameterVersions.find(variable);
                if (initial == parameterVersions.end()) {
                    value.inputs.push_back(numeric_limits<size_t>::max());
                } else {
                    value.inputs.push_back(initial->second);
                }
            }
            for (size_t predecessor : blocks[block].predecessors) {
                const auto incomingVersion = outgoing[predecessor].find(variable);
                value.inputs.push_back(
                    incomingVersion == outgoing[predecessor].end()
                        ? numeric_limits<size_t>::max()
                        : incomingVersion->second);
            }
        }
    }

    for (size_t i = 0; i < function.instructions.size(); ++i) {
        const Instruction& instruction = function.instructions[i];
        if (definitionVersions[i] == numeric_limits<size_t>::max()) {
            continue;
        }
        SsaValue value;
        if (instruction.kind == Instruction::Kind::Call) {
            value.kind = SsaValue::Kind::Overdefined;
        } else if (instruction.kind == Instruction::Kind::Copy) {
            if (instruction.first.constant) {
                value.kind = SsaValue::Kind::Constant;
                value.constant = instruction.first.value;
            } else {
                value.kind = SsaValue::Kind::Copy;
                value.firstVersion = firstUse[i];
            }
        } else if (instruction.kind == Instruction::Kind::Unary) {
            value.kind = SsaValue::Kind::Unary;
            value.op = instruction.op;
            value.firstConstant = instruction.first.constant;
            value.firstLiteral = instruction.first.value;
            value.firstVersion = firstUse[i];
        } else if (instruction.kind == Instruction::Kind::Binary) {
            value.kind = SsaValue::Kind::Binary;
            value.op = instruction.op;
            value.firstConstant = instruction.first.constant;
            value.firstLiteral = instruction.first.value;
            value.firstVersion = firstUse[i];
            value.secondConstant = instruction.second.constant;
            value.secondLiteral = instruction.second.value;
            value.secondVersion = secondUse[i];
        } else {
            value.kind = SsaValue::Kind::Overdefined;
        }
        values[definitionVersions[i]] = std::move(value);
    }

    vector<LatticeValue> lattice(values.size());
    for (size_t i = 0; i < values.size(); ++i) {
        if (values[i].kind == SsaValue::Kind::Constant) {
            lattice[i] = {LatticeValue::Kind::Constant, values[i].constant};
        } else if (values[i].kind == SsaValue::Kind::Overdefined) {
            lattice[i].kind = LatticeValue::Kind::Overdefined;
        }
    }
    auto operandValue = [&](bool constant, int32_t literal, size_t version) {
        if (constant) {
            return LatticeValue{LatticeValue::Kind::Constant, literal};
        }
        if (version == numeric_limits<size_t>::max()) {
            return LatticeValue{LatticeValue::Kind::Overdefined, 0};
        }
        return lattice[version];
    };

    do {
        changed = false;
        for (size_t i = 0; i < values.size(); ++i) {
            const SsaValue& value = values[i];
            LatticeValue next = lattice[i];
            if (value.kind == SsaValue::Kind::Copy) {
                next = operandValue(false, 0, value.firstVersion);
            } else if (value.kind == SsaValue::Kind::Unary) {
                const LatticeValue operand =
                    operandValue(value.firstConstant, value.firstLiteral,
                                 value.firstVersion);
                if (operand.kind == LatticeValue::Kind::Overdefined) {
                    next.kind = LatticeValue::Kind::Overdefined;
                } else if (operand.kind == LatticeValue::Kind::Constant) {
                    int32_t result;
                    if (evaluateUnary(value.op, operand.constant, result)) {
                        next = {LatticeValue::Kind::Constant, result};
                    }
                }
            } else if (value.kind == SsaValue::Kind::Binary) {
                const LatticeValue left =
                    operandValue(value.firstConstant, value.firstLiteral,
                                 value.firstVersion);
                const LatticeValue right =
                    operandValue(value.secondConstant, value.secondLiteral,
                                 value.secondVersion);
                if (left.kind == LatticeValue::Kind::Overdefined ||
                    right.kind == LatticeValue::Kind::Overdefined) {
                    next.kind = LatticeValue::Kind::Overdefined;
                } else if (left.kind == LatticeValue::Kind::Constant &&
                           right.kind == LatticeValue::Kind::Constant) {
                    int32_t result;
                    if (evaluateBinary(value.op, left.constant, right.constant,
                                       result)) {
                        next = {LatticeValue::Kind::Constant, result};
                    } else {
                        next.kind = LatticeValue::Kind::Overdefined;
                    }
                }
            } else if (value.kind == SsaValue::Kind::Phi) {
                bool sawConstant = false;
                bool overdefined = false;
                int32_t constant = 0;
                for (size_t input : value.inputs) {
                    if (input == numeric_limits<size_t>::max()) {
                        overdefined = true;
                        break;
                    }
                    const LatticeValue& incomingValue = lattice[input];
                    if (incomingValue.kind == LatticeValue::Kind::Overdefined) {
                        overdefined = true;
                        break;
                    }
                    if (incomingValue.kind == LatticeValue::Kind::Constant) {
                        if (sawConstant && constant != incomingValue.constant) {
                            overdefined = true;
                            break;
                        }
                        sawConstant = true;
                        constant = incomingValue.constant;
                    }
                }
                if (overdefined) {
                    next.kind = LatticeValue::Kind::Overdefined;
                } else if (sawConstant) {
                    next = {LatticeValue::Kind::Constant, constant};
                }
            }
            if (!(next == lattice[i])) {
                lattice[i] = next;
                changed = true;
            }
        }
    } while (changed);

    bool rewritten = false;
    for (size_t i = 0; i < function.instructions.size(); ++i) {
        Instruction& instruction = function.instructions[i];
        auto substitute = [&](Operand& operand, size_t version) {
            if (operand.constant || version == numeric_limits<size_t>::max()) {
                return;
            }
            const LatticeValue& value = lattice[version];
            if (value.kind == LatticeValue::Kind::Constant) {
                operand.constant = true;
                operand.value = value.constant;
                operand.name.clear();
                rewritten = true;
            }
        };
        substitute(instruction.first, firstUse[i]);
        substitute(instruction.second, secondUse[i]);
    }
    return rewritten;
}

static void addOperandUse(const Operand& operand, set<string>& uses) {
    if (!operand.constant && !operand.name.empty()) {
        uses.insert(operand.name);
    }
}

static set<string> instructionUses(const Instruction& instruction) {
    set<string> uses;
    switch (instruction.kind) {
    case Instruction::Kind::Copy:
    case Instruction::Kind::Unary:
    case Instruction::Kind::Param:
    case Instruction::Kind::If:
    case Instruction::Kind::IfFalse:
    case Instruction::Kind::Return:
    case Instruction::Kind::PrintI32:
    case Instruction::Kind::PrintBool:
        addOperandUse(instruction.first, uses);
        break;
    case Instruction::Kind::Binary:
    case Instruction::Kind::IfRel:
        addOperandUse(instruction.first, uses);
        addOperandUse(instruction.second, uses);
        break;
    default:
        break;
    }
    return uses;
}

static bool isPureAssignment(const Instruction& instruction) {
    if (instruction.dest.empty()) {
        return false;
    }
    if (instruction.kind == Instruction::Kind::Copy ||
        instruction.kind == Instruction::Kind::Unary) {
        return true;
    }
    if (instruction.kind == Instruction::Kind::Binary) {
        return instruction.op != "/";
    }
    return false;
}

static bool eliminateDeadCode(Function& function) {
    const vector<BasicBlock> blocks = buildCfg(function);
    if (blocks.empty()) {
        return false;
    }

    vector<set<string>> blockUse(blocks.size());
    vector<set<string>> blockDef(blocks.size());
    for (size_t block = 0; block < blocks.size(); ++block) {
        for (size_t i = blocks[block].start; i < blocks[block].end; ++i) {
            const Instruction& instruction = function.instructions[i];
            for (const string& use : instructionUses(instruction)) {
                if (!blockDef[block].count(use)) {
                    blockUse[block].insert(use);
                }
            }
            if (!instruction.dest.empty()) {
                blockDef[block].insert(instruction.dest);
            }
        }
    }

    vector<set<string>> liveIn(blocks.size());
    vector<set<string>> liveOut(blocks.size());
    bool changed;
    do {
        changed = false;
        for (size_t reverse = blocks.size(); reverse > 0; --reverse) {
            const size_t block = reverse - 1;
            set<string> out;
            for (size_t successor : blocks[block].successors) {
                out.insert(liveIn[successor].begin(), liveIn[successor].end());
            }
            set<string> in = blockUse[block];
            for (const string& variable : out) {
                if (!blockDef[block].count(variable)) {
                    in.insert(variable);
                }
            }
            if (in != liveIn[block] || out != liveOut[block]) {
                liveIn[block] = std::move(in);
                liveOut[block] = std::move(out);
                changed = true;
            }
        }
    } while (changed);

    vector<bool> remove(function.instructions.size(), false);
    bool anyChange = false;
    for (size_t block = 0; block < blocks.size(); ++block) {
        set<string> live = liveOut[block];
        for (size_t reverse = blocks[block].end;
             reverse > blocks[block].start;
             --reverse) {
            const size_t index = reverse - 1;
            Instruction& instruction = function.instructions[index];
            const auto uses = instructionUses(instruction);
            if (isPureAssignment(instruction) &&
                !live.count(instruction.dest)) {
                remove[index] = true;
                anyChange = true;
                continue;
            }
            if (instruction.kind == Instruction::Kind::Call &&
                instruction.hasResult && !live.count(instruction.dest)) {
                instruction.hasResult = false;
                instruction.dest.clear();
                anyChange = true;
            }
            if (!instruction.dest.empty()) {
                live.erase(instruction.dest);
            }
            live.insert(uses.begin(), uses.end());
        }
    }

    if (anyChange) {
        vector<Instruction> retained;
        retained.reserve(function.instructions.size());
        for (size_t i = 0; i < function.instructions.size(); ++i) {
            if (!remove[i]) {
                retained.push_back(std::move(function.instructions[i]));
            }
        }
        function.instructions = std::move(retained);
    }
    return anyChange;
}

static string formatOperand(const Operand& operand) {
    return operand.constant ? to_string(operand.value) : operand.name;
}

static string formatInstruction(const Instruction& instruction) {
    switch (instruction.kind) {
    case Instruction::Kind::Label:
        return instruction.name.empty() ? "" : instruction.name + ":";
    case Instruction::Kind::Copy:
        return instruction.dest + " = " + formatOperand(instruction.first);
    case Instruction::Kind::Unary:
        return instruction.dest + " = " + instruction.op + " " +
               formatOperand(instruction.first);
    case Instruction::Kind::Binary:
        return instruction.dest + " = " + formatOperand(instruction.first) +
               " " + instruction.op + " " + formatOperand(instruction.second);
    case Instruction::Kind::Goto:
        return "goto " + instruction.name;
    case Instruction::Kind::If:
        return "if " + formatOperand(instruction.first) + " goto " +
               instruction.name;
    case Instruction::Kind::IfFalse:
        return "ifFalse " + formatOperand(instruction.first) + " goto " +
               instruction.name;
    case Instruction::Kind::IfRel:
        return "if " + formatOperand(instruction.first) + " " + instruction.op +
               " " + formatOperand(instruction.second) + " goto " +
               instruction.name;
    case Instruction::Kind::Param:
        return "param " + formatOperand(instruction.first);
    case Instruction::Kind::Call:
        if (instruction.hasResult) {
            return instruction.dest + " = call " + instruction.name + ", " +
                   to_string(instruction.count);
        }
        return "call " + instruction.name + ", " +
               to_string(instruction.count);
    case Instruction::Kind::Return:
        return instruction.hasResult ? "return " + formatOperand(instruction.first)
                                     : "return";
    case Instruction::Kind::PrintI32:
        return "print_i32 " + formatOperand(instruction.first);
    case Instruction::Kind::PrintBool:
        return "print_bool " + formatOperand(instruction.first);
    }
    return "";
}

static bool optimize(Function& function) {
    bool anyChange = false;
    for (;;) {
        bool changed = removeUnreachableBlocks(function);
        changed |= simplifyControlFlow(function);
        changed |= propagateCopies(function);
        changed |= propagateConstants(function);
        changed |= ssaConstantPropagation(function);
        changed |= loopInvariantCodeMotion(function);
        changed |= removeUnreachableBlocks(function);
        changed |= simplifyControlFlow(function);
        changed |= eliminateDeadCode(function);
        anyChange |= changed;
        if (!changed) {
            break;
        }
    }
    return anyChange;
}

static void writeTac(const vector<Function>& functions, ostream& output) {
    for (const Function& function : functions) {
        output << function.header << '\n';
        for (const Instruction& instruction : function.instructions) {
            const string text = formatInstruction(instruction);
            if (!text.empty()) {
                if (instruction.kind == Instruction::Kind::Label) {
                    output << text << '\n';
                } else {
                    output << '\t' << text << '\n';
                }
            }
        }
        output << "endfunc\n";
    }
}

int main(int argc, char* argv[]) {
    if (argc != 3) {
        cerr << "Usage: " << argv[0] << " <input.tac> <output.tac>\n";
        return 1;
    }

    try {
        ifstream input(argv[1]);
        if (!input) {
            throw OptimizerError(-1, "cannot open TAC input: " +
                                      string(argv[1]));
        }
        vector<Function> functions = readTac(input);
        for (Function& function : functions) {
            optimize(function);
        }
        ofstream output(argv[2], ios::out | ios::trunc);
        if (!output) {
            throw OptimizerError(-1, "cannot open TAC output: " +
                                      string(argv[2]));
        }
        writeTac(functions, output);
        if (!output) {
            throw OptimizerError(-1, "failed while writing optimized TAC");
        }
    } catch (const OptimizerError& error) {
        cerr << "Optimizer: ERROR at " << error.line << ": "
             << error.what() << '\n';
        return 1;
    } catch (const exception& error) {
        cerr << "Optimizer: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
