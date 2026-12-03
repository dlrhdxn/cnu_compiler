#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>

#include "json.hpp"

using json = nlohmann::json;
using namespace std;

static int32_t wrapI32(int64_t value) {
    const int64_t modulus = int64_t{1} << 32;
    value %= modulus;
    if (value < 0) value += modulus;
    if (value > numeric_limits<int32_t>::max()) value -= modulus;
    return static_cast<int32_t>(value);
}

static bool intLiteral(const json& expression, int32_t& value) {
    if (expression.value("node", string()) != "IntLiteral") return false;
    value = expression.at("value").get<int32_t>();
    return true;
}

static bool boolLiteral(const json& expression, bool& value) {
    if (expression.value("node", string()) != "BoolLiteral") return false;
    value = expression.at("value").get<bool>();
    return true;
}

static json literal(const json& source, int32_t value) {
    json result = {
        {"node", "IntLiteral"},
        {"value", value},
        {"type", "i32"}
    };
    if (source.contains("_tokenIndex")) {
        result["_tokenIndex"] = source["_tokenIndex"];
    }
    return result;
}

static json literal(const json& source, bool value) {
    json result = {
        {"node", "BoolLiteral"},
        {"value", value},
        {"type", "bool"}
    };
    if (source.contains("_tokenIndex")) {
        result["_tokenIndex"] = source["_tokenIndex"];
    }
    return result;
}

static json withSourceLocation(json replacement, const json& source) {
    if (source.contains("_tokenIndex")) {
        replacement["_tokenIndex"] = source["_tokenIndex"];
    }
    if (source.contains("type")) {
        replacement["type"] = source["type"];
    }
    return replacement;
}

static bool discardable(const json& expression) {
    const string kind = expression.value("node", string());
    if (kind == "CallExpr" || kind == "AssignExpr") return false;
    if (kind == "BinaryExpr" && expression.at("op") == "/") {
        int32_t divisor;
        if (!intLiteral(expression.at("right"), divisor) || divisor == 0) {
            return false;
        }
    }
    for (const auto& item : expression.items()) {
        if (item.value().is_object() && item.value().contains("node") &&
            !discardable(item.value())) {
            return false;
        }
        if (item.value().is_array()) {
            for (const json& child : item.value()) {
                if (child.is_object() && child.contains("node") &&
                    !discardable(child)) {
                    return false;
                }
            }
        }
    }
    return true;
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

static bool foldExpression(json& expression);

static bool replaceWithChild(json& expression, const string& key) {
    expression = withSourceLocation(expression.at(key), expression);
    return true;
}

static bool foldExpression(json& expression) {
    const string kind = expression.value("node", string());
    bool changed = false;

    if (kind == "ParenExpr") {
        changed = foldExpression(expression["expr"]);
        const string childKind = expression["expr"].value("node", string());
        if (childKind == "IntLiteral" || childKind == "BoolLiteral") {
            replaceWithChild(expression, "expr");
            changed = true;
        }
        return changed;
    }

    if (kind == "UnaryExpr") {
        changed = foldExpression(expression["operand"]);
        int32_t value;
        if (intLiteral(expression["operand"], value) &&
            expression.at("op") == "-") {
            expression = literal(expression, wrapI32(-static_cast<int64_t>(value)));
            return true;
        }
        bool boolean;
        if (boolLiteral(expression["operand"], boolean) &&
            expression.at("op") == "!") {
            expression = literal(expression, !boolean);
            return true;
        }
        return changed;
    }

    if (kind == "BinaryExpr") {
        const string op = expression.at("op").get<string>();
        changed = foldExpression(expression["left"]);

        if (op == "&&" || op == "||") {
            bool left;
            if (boolLiteral(expression["left"], left)) {
                if ((op == "&&" && !left) || (op == "||" && left)) {
                    expression = literal(expression, left);
                    return true;
                }
                changed |= foldExpression(expression["right"]);
                replaceWithChild(expression, "right");
                return true;
            }

            changed |= foldExpression(expression["right"]);
            bool right;
            if (boolLiteral(expression["right"], right)) {
                if ((op == "&&" && right) || (op == "||" && !right)) {
                    replaceWithChild(expression, "left");
                    return true;
                }
                if (discardable(expression["left"])) {
                    expression = literal(expression, right);
                    return true;
                }
            }
        } else {
            changed |= foldExpression(expression["right"]);
        }

        int32_t left;
        int32_t right;
        int32_t result;
        bool leftBool;
        bool rightBool;
        if (op == "==" || op == "!=") {
            if (boolLiteral(expression["left"], leftBool) &&
                boolLiteral(expression["right"], rightBool)) {
                expression = literal(
                    expression, op == "==" ? leftBool == rightBool
                                            : leftBool != rightBool);
                return true;
            }
        }
        if (intLiteral(expression["left"], left) &&
            intLiteral(expression["right"], right) &&
            evaluateBinary(op, left, right, result)) {
            const string type = expression.at("type").get<string>();
            expression = type == "bool"
                ? literal(expression, result != 0)
                : literal(expression, result);
            return true;
        }
        return changed;
    }

    if (kind == "CallExpr") {
        for (json& argument : expression["args"]) {
            changed |= foldExpression(argument);
        }
    } else if (kind == "AssignExpr") {
        changed = foldExpression(expression["value"]);
    }
    return changed;
}

static bool foldBlock(json& block);

static bool foldStatement(json& statement, bool& changed) {
    const string kind = statement.value("node", string());
    if (kind == "Block") {
        changed |= foldBlock(statement);
    } else if (kind == "VarDecl") {
        changed |= foldExpression(statement["init"]);
    } else if (kind == "ExprStmt") {
        changed |= foldExpression(statement["expr"]);
    } else if (kind == "PrintStmt") {
        changed |= foldExpression(statement["value"]);
    } else if (kind == "ReturnStmt") {
        if (!statement["value"].is_null()) {
            changed |= foldExpression(statement["value"]);
        }
    } else if (kind == "IfStmt") {
        changed |= foldExpression(statement["cond"]);
        changed |= foldBlock(statement["then"]);
        if (!statement["else"].is_null()) {
            if (statement["else"].value("node", string()) == "Block") {
                changed |= foldBlock(statement["else"]);
            } else {
                foldStatement(statement["else"], changed);
            }
        }

        bool condition;
        if (boolLiteral(statement["cond"], condition)) {
            if (condition) {
                replaceWithChild(statement, "then");
            } else if (statement["else"].is_null()) {
                return false;
            } else {
                replaceWithChild(statement, "else");
            }
            changed = true;
        }
    } else if (kind == "WhileStmt") {
        changed |= foldExpression(statement["cond"]);
        changed |= foldBlock(statement["body"]);
        bool condition;
        if (boolLiteral(statement["cond"], condition) && !condition) {
            changed = true;
            return false;
        }
    }
    return true;
}

static bool foldBlock(json& block) {
    bool changed = false;
    json& statements = block["stmts"];
    for (size_t i = 0; i < statements.size();) {
        if (!foldStatement(statements[i], changed)) {
            statements.erase(i);
            changed = true;
        } else {
            ++i;
        }
    }
    return changed;
}

int main(int argc, char* argv[]) {
    if (argc != 3) {
        cerr << "Usage: " << argv[0] << " <input.ast.json> <output.ast.json>\n";
        return 1;
    }

    try {
        ifstream input(argv[1]);
        if (!input) {
            throw runtime_error("cannot open AST input: " + string(argv[1]));
        }

        json ast = json::parse(input);
        if (!ast.is_object() || ast.value("node", string()) != "Program" ||
            !ast.contains("functions") || !ast["functions"].is_array()) {
            throw runtime_error(
                "input JSON root must be a Program node with a functions array");
        }

        bool changed = false;
        for (json& function : ast["functions"]) {
            changed |= foldBlock(function.at("body"));
        }

        error_code pathError;
        const filesystem::path inputPath =
            filesystem::weakly_canonical(argv[1], pathError);
        if (pathError) {
            throw runtime_error("cannot resolve input path: " +
                                pathError.message());
        }
        const filesystem::path outputPath =
            filesystem::weakly_canonical(argv[2], pathError);
        if (pathError) {
            throw runtime_error("cannot resolve output path: " +
                                pathError.message());
        }
        if (inputPath == outputPath) {
            throw runtime_error("AST input and output must be different files");
        }

        ofstream output(argv[2], ios::out | ios::trunc);
        if (!output) {
            throw runtime_error("cannot open AST output: " + string(argv[2]));
        }
        output << ast.dump(2) << '\n';
        output.flush();
        if (!output) {
            throw runtime_error("failed to write AST output: " +
                                string(argv[2]));
        }
        cerr << "AST optimizer: " << (changed ? "optimized" : "no changes")
             << '\n';
    } catch (const exception& error) {
        cerr << "AST optimizer: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
