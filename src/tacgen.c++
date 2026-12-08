#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <sstream>
#include <string>

#include "json.hpp"

using json = nlohmann::json;
using namespace std;

static bool isArrayType(const string& type) {
    return type.size() >= 5 && type.front() == '[' && type.back() == ']';
}

static string arrayElementType(const string& type) {
    const size_t separator = type.rfind(';');
    return isArrayType(type) && separator != string::npos
        ? type.substr(1, separator - 1) : string();
}

class TacGenerationError : public runtime_error {
public:
    int tokenIndex;

    TacGenerationError(int token, const string& message)
        : runtime_error(message), tokenIndex(token) {}
};

class TacGenerator {
    struct LoopTargets {
        string breakLabel;
        string continueLabel;
    };

    ostream& out;
    int tempIndex = 0;
    int labelIndex = 0;
    map<string, string> functionNames;
    vector<LoopTargets> loopStack;

    static bool isTacReserved(const string& name) {
        static const set<string> reserved = {
            "func", "endfunc", "goto", "if", "ifFalse", "param", "call",
            "return", "print_i32", "print_bool"
        };
        return reserved.count(name) != 0;
    }

    [[noreturn]] static void fail(const json& node, const string& message) {
        throw TacGenerationError(node.value("_tokenIndex", -1), message);
    }

    string newTemp() {
        return "t" + to_string(++tempIndex);
    }

    string newLabel() {
        return "L" + to_string(++labelIndex);
    }

    static bool containsAssignment(const json& expression) {
        if (expression.is_object()) {
            const string kind = expression.value("node", string());
            if (kind == "AssignExpr" || kind == "CompoundAssignExpr" ||
                kind == "IncDecExpr") {
                return true;
            }
            for (const auto& [key, child] : expression.items()) {
                if (containsAssignment(child)) {
                    return true;
                }
            }
        } else if (expression.is_array()) {
            for (const json& child : expression) {
                if (containsAssignment(child)) {
                    return true;
                }
            }
        }
        return false;
    }

    void emit(const string& code) {
        out << '\t' << code << '\n';
    }

    void emitLabel(const string& label) {
        out << label << ":\n";
    }

    static string variableName(const json& variable) {
        const string kind = variable.at("node").get<string>();
        if (kind == "Identifier") {
            return variable.at("name").get<string>() + "_" +
                   to_string(variable.at("decl").get<int>());
        }
        return variable.at("name").get<string>() + "_" +
               to_string(variable.at("id").get<int>());
    }

    string functionName(const json& call) const {
        const string name = call.at("name").get<string>();
        const auto function = functionNames.find(name);
        if (function == functionNames.end()) {
            fail(call, "function is not defined: " + name);
        }
        return function->second;
    }

    string translateExpression(const json& expression) {
        const string kind = expression.at("node").get<string>();

        if (kind == "IntLiteral") {
            return to_string(expression.at("value").get<int>());
        }
        if (kind == "BoolLiteral") {
            return expression.at("value").get<bool>() ? "1" : "0";
        }
        if (kind == "Identifier") {
            return variableName(expression);
        }
        if (kind == "ParenExpr") {
            return translateExpression(expression.at("expr"));
        }
        if (kind == "ArrayLiteral") {
            const string elementType = arrayElementType(expression.at("type").get<string>());
            const json& elements = expression.at("elements");
            const string array = newTemp();
            emit(array + " = newarray " + elementType + " " + to_string(elements.size()));
            for (size_t i = 0; i < elements.size(); ++i) {
                const string value = translateExpression(elements[i]);
                emit(array + "[" + to_string(i) + "] = " + value);
            }
            return array;
        }
        if (kind == "ArrayRepeatExpr") {
            const string elementType = arrayElementType(expression.at("type").get<string>());
            const int32_t length = expression.at("length").get<int32_t>();
            const string array = newTemp();
            emit(array + " = newarray " + elementType + " " + to_string(length));
            const string value = translateExpression(expression.at("value"));
            emit("arrayfill " + array + " " + value);
            return array;
        }
        if (kind == "IndexExpr") {
            const string array = translateExpression(expression.at("array"));
            const string index = translateExpression(expression.at("index"));
            const string result = newTemp();
            emit(result + " = " + array + "[" + index + "]");
            return result;
        }
        if (kind == "ArrayLenExpr") {
            const string array = translateExpression(expression.at("array"));
            const string result = newTemp();
            emit(result + " = arraylength " + array);
            return result;
        }
        if (kind == "UnaryExpr") {
            const string operand = translateExpression(expression.at("operand"));
            const string result = newTemp();
            emit(result + " = " + expression.at("op").get<string>() + " " + operand);
            return result;
        }
        if (kind == "BinaryExpr") {
            const string op = expression.at("op").get<string>();
            if (op == "&&" || op == "||") {
                const string left = translateExpression(expression.at("left"));
                const string result = newTemp();
                const string shortCircuit = newLabel();
                const string done = newLabel();

                if (op == "&&") {
                    emit("ifFalse " + left + " goto " + shortCircuit);
                } else {
                    emit("if " + left + " goto " + shortCircuit);
                }

                const string right = translateExpression(expression.at("right"));
                emit(result + " = " + right);
                emit("goto " + done);
                emitLabel(shortCircuit);
                emit(result + (op == "&&" ? " = 0" : " = 1"));
                emitLabel(done);
                return result;
            }

            string left = translateExpression(expression.at("left"));
            if (containsAssignment(expression.at("right"))) {
                const string savedLeft = newTemp();
                emit(savedLeft + " = " + left);
                left = savedLeft;
            }
            const string right = translateExpression(expression.at("right"));
            const string result = newTemp();
            emit(result + " = " + left + " " + op + " " + right);
            return result;
        }
        if (kind == "AssignExpr") {
            const json* target = &expression.at("target");
            while (target->at("node") == "ParenExpr") {
                target = &target->at("expr");
            }
            if (target->at("node") == "IndexExpr") {
                const string array = translateExpression(target->at("array"));
                const string index = translateExpression(target->at("index"));
                const string value = translateExpression(expression.at("value"));
                emit(array + "[" + index + "] = " + value);
                return value;
            }
            if (target->at("node") != "Identifier") {
                fail(*target, "assignment target is not an identifier");
            }
            const string value = translateExpression(expression.at("value"));
            const string destination = variableName(*target);
            const string type = target->at("type").get<string>();
            emit(destination + (isArrayType(type) ? " = arraycopy " : " = ") + value);
            return destination;
        }
        if (kind == "CompoundAssignExpr") {
            const json* target = &expression.at("target");
            while (target->at("node") == "ParenExpr") {
                target = &target->at("expr");
            }
            const string kind = target->at("node").get<string>();
            if (kind != "Identifier" && kind != "IndexExpr") {
                fail(*target, "compound assignment target is not an identifier");
            }
            const string previous = newTemp();
            string destination, array, index;
            if (kind == "Identifier") {
                destination = variableName(*target);
                emit(previous + " = " + destination);
            } else {
                array = translateExpression(target->at("array"));
                index = translateExpression(target->at("index"));
                emit(previous + " = " + array + "[" + index + "]");
            }
            const string right = translateExpression(expression.at("value"));
            const string result = newTemp();
            const string op = expression.at("op").get<string>();
            emit(result + " = " + previous + " " + op.substr(0, op.size() - 1) + " " + right);
            if (kind == "Identifier") emit(destination + " = " + result);
            else emit(array + "[" + index + "] = " + result);
            return result;
        }
        if (kind == "IncDecExpr") {
            const json* target = &expression.at("target");
            while (target->at("node") == "ParenExpr") {
                target = &target->at("expr");
            }
            const string kind = target->at("node").get<string>();
            if (kind != "Identifier" && kind != "IndexExpr") {
                fail(*target, "increment/decrement target is not an identifier");
            }
            const string previous = newTemp();
            const string result = newTemp();
            string destination, array, index;
            if (kind == "Identifier") {
                destination = variableName(*target);
                emit(previous + " = " + destination);
            } else {
                array = translateExpression(target->at("array"));
                index = translateExpression(target->at("index"));
                emit(previous + " = " + array + "[" + index + "]");
            }
            const string op = expression.at("op") == "++" ? "+" : "-";
            emit(result + " = " + previous + " " + op + " 1");
            if (kind == "Identifier") emit(destination + " = " + result);
            else emit(array + "[" + index + "] = " + result);
            return expression.at("prefix").get<bool>() ? result : previous;
        }
        if (kind == "CallExpr") {
            const json& arguments = expression.at("args");
            for (const json& argument : arguments) {
                const string value = translateExpression(argument);
                emit("param " + value);
            }
            const string name = functionName(expression);
            const string count = to_string(arguments.size());
            if (expression.at("type").is_null()) {
                emit("call " + name + ", " + count);
                return "";
            }
            const string result = newTemp();
            emit(result + " = call " + name + ", " + count);
            return result;
        }

        fail(expression, "unsupported expression node: " + kind);
    }

    bool translateBlock(const json& block, const string& resumeLabel = "",
                        optional<size_t> resumeBefore = nullopt) {
        const json& statements = block.at("stmts");
        if (resumeBefore && *resumeBefore > statements.size()) {
            fail(block, "loop continuation point is outside its body");
        }

        bool terminates = false;
        bool resumeEmitted = false;
        for (size_t i = 0; i < statements.size(); ++i) {
            if (resumeBefore && i == *resumeBefore) {
                emitLabel(resumeLabel);
                terminates = false;
                resumeEmitted = true;
            }
            if (!terminates) {
                terminates = translateStatement(statements[i]);
            }
        }
        if (resumeBefore && !resumeEmitted && *resumeBefore == statements.size()) {
            emitLabel(resumeLabel);
            terminates = false;
        }
        return terminates;
    }

    bool translateStatement(const json& statement) {
        const string kind = statement.at("node").get<string>();

        if (kind == "Block") {
            return translateBlock(statement);
        }
        if (kind == "VarDecl") {
            const string value = translateExpression(statement.at("init"));
            const string type = statement.at("type").is_string()
                ? statement.at("type").get<string>() : string();
            emit(variableName(statement) + (isArrayType(type) ? " = arraycopy " : " = ") + value);
            return false;
        }
        if (kind == "ExprStmt") {
            translateExpression(statement.at("expr"));
            return false;
        }
        if (kind == "PrintStmt") {
            const json& value = statement.at("value");
            const string operand = translateExpression(value);
            const string type = value.at("type").get<string>();
            if (type != "i32" && type != "bool") {
                fail(value, "print expression must have type i32 or bool");
            }
            emit(string(type == "i32" ? "print_i32 " : "print_bool ") + operand);
            return false;
        }
        if (kind == "ReturnStmt") {
            if (statement.at("value").is_null()) {
                emit("return");
            } else {
                emit("return " + translateExpression(statement.at("value")));
            }
            return true;
        }
        if (kind == "BreakStmt" || kind == "ContinueStmt") {
            if (loopStack.empty()) {
                fail(statement, kind == "BreakStmt" ? "break outside loop" : "continue outside loop");
            }
            const LoopTargets& loop = loopStack.back();
            emit("goto " + (kind == "BreakStmt" ? loop.breakLabel : loop.continueLabel));
            return true;
        }
        if (kind == "IfStmt") {
            const string condition = translateExpression(statement.at("cond"));
            const string otherwise = newLabel();
            const json& alternative = statement.at("else");
            if (alternative.is_null()) {
                emit("ifFalse " + condition + " goto " + otherwise);
                translateBlock(statement.at("then"));
                emitLabel(otherwise);
                return false;
            }

            emit("ifFalse " + condition + " goto " + otherwise);
            const bool thenTerminates = translateBlock(statement.at("then"));
            const string done = thenTerminates ? "" : newLabel();
            if (!thenTerminates) {
                emit("goto " + done);
            }

            emitLabel(otherwise);
            bool elseTerminates;
            if (alternative.at("node") == "Block") {
                elseTerminates = translateBlock(alternative);
            } else {
                elseTerminates = translateStatement(alternative);
            }
            if (!thenTerminates) {
                emitLabel(done);
            }
            return thenTerminates && elseTerminates;
        }
        if (kind == "WhileStmt") {
            const string start = newLabel();
            const string done = newLabel();
            const bool hasResumePoint = statement.contains("_continueBefore");
            const string continueTarget = hasResumePoint ? newLabel() : start;
            emitLabel(start);
            const string condition = translateExpression(statement.at("cond"));
            emit("ifFalse " + condition + " goto " + done);
            loopStack.push_back({done, continueTarget});
            optional<size_t> resumeBefore;
            if (hasResumePoint) {
                resumeBefore = statement.at("_continueBefore").get<size_t>();
            }
            const bool bodyTerminates = translateBlock(
                statement.at("body"), continueTarget, resumeBefore);
            loopStack.pop_back();
            if (!bodyTerminates) {
                emit("goto " + start);
            }
            emitLabel(done);
            return false;
        }

        fail(statement, "unsupported statement node: " + kind);
    }

    void translateFunction(const json& function) {
        tempIndex = 0;
        labelIndex = 0;
        loopStack.clear();
        
        out << "func " << functionNames.at(function.at("name").get<string>()) << '(';
        bool first = true;
        for (const json& parameter : function.at("params")) {
            if (!first) {
                out << ", ";
            }
            first = false;
            out << variableName(parameter);
        }
        out << ")\n";
        translateBlock(function.at("body"));
        out << "endfunc\n";
    }

    void trannslateProgram(const json& program){
        if (program.at("node") != "Program") {
            throw runtime_error("input JSON root must be a Program node");
        }

        set<string> usedNames;
        for (const json& function : program.at("functions")) {
            usedNames.insert(function.at("name").get<string>());
        }
        for (const json& function : program.at("functions")) {
            const string name = function.at("name").get<string>();
            string tacName = name;
            if (isTacReserved(tacName)) {
                tacName = "fn_" + name;
                while (usedNames.count(tacName) != 0 || isTacReserved(tacName)) {
                    tacName.insert(tacName.begin(), '_');
                }
                usedNames.insert(tacName);
            }
            functionNames.emplace(name, tacName);
        }

        for (const json& function : program.at("functions")) {
            translateFunction(function);
        }
    }

public:
    explicit TacGenerator(ostream& output) : out(output) {}

    void process(const json& program) {
        trannslateProgram(program);
    }
};

int main(int argc, char* argv[]) {
    if (argc != 4) {
        cerr << "Usage: " << argv[0] << " <ast.json> <log.log> <output.tac>\n";
        return 1;
    }

    ofstream logf(argv[2], ios::out | ios::trunc);
    if (!logf) {
        cerr << "TAC generator: cannot open log file: " << argv[2] << '\n';
        return 1;
    }

    ifstream input(argv[1]);
    if (!input) {
        const string message = "cannot open input file: " + string(argv[1]);
        cerr << "TAC generator: ERROR at -1: " << message << '\n';
        return 1;
    }
    
    try {
        const json ast = json::parse(input);
        ostringstream generated;
        TacGenerator generator(generated);
        generator.process(ast);
        ofstream outputFile(argv[3], ios::out | ios::trunc);
        if (!outputFile) {
            throw runtime_error("cannot open TAC output: " + string(argv[3]));
        }
        outputFile << generated.str();
        outputFile.flush();
        if (!outputFile) {
            throw runtime_error("failed while writing TAC output: " + string(argv[3]));
        }
        
    } catch (const TacGenerationError& error) {
        const string message = "ERROR at " + to_string(error.tokenIndex) +
                               ": " + error.what();
        logf << message << '\n';
        cerr << "TAC generator: " << message << '\n';
        return 1;
    } catch (const exception& error) {
        logf << error.what() << '\n';
        cerr << "TAC generator: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
