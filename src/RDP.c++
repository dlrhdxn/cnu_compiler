#include <charconv>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "json.hpp"
using namespace std;
using json = nlohmann::json;

struct Token{
    string type;
    string value;

    //os 의 오버로딩 -> friend 로 static 선언
    friend ostream& operator<<(ostream& os,const Token& t){os << t.type << "('" << t.value << "')"; return os;}
};

struct ParseError{
    Token t;
    int line;
    string message;
    ParseError(const Token& t, int line, string message = "")
        : t(t), line(line), message(std::move(message)) {}
    friend ostream& operator<<(ostream& os,const ParseError& e){
        os << "ERROR at " << e.line << ": ";
        if (e.message.empty()) os << e.t;
        else os << e.message;
        return os << '\n';
    }
};
struct SemanticError{
    int tokenIndex;
    string code;
    friend ostream& operator<<(ostream& os,const SemanticError& e){
        os << "ERROR at " << e.tokenIndex << ": " << e.code;
        return os;
    }
};

struct CST{
    string name;
    Token token;

    vector<CST*> childs;
    CST* parent;

    int depth;

    // CST(){name = ""; token = {}; childs = vector<CST*>(); parent = nullptr;}
    ~CST(){for(auto c : childs) delete c;} // nullptr 초기화?

    friend ostream& operator<<(ostream& os, const CST& n){
        if(n.parent != nullptr){
            for(int i = 0; i < n.depth; i++) os << "  ";
            if(n.name == "") os << n.token << '\n';
            else os << n.name << '\n';
        }

        for(auto c : n.childs){
            os << *c;
        }
        return os;
    }

    CST* root(){
        CST* n = this;
        while(n->parent != nullptr) n = n->parent;
        return n;
    }
};
string typeFromJson(const json& Jtype) {
    if (Jtype.is_null()) return "";
    return Jtype.get<string>();
}

json typeToJson(const string& Stype) {
    return Stype == "" ? json(nullptr) : json(Stype);
}

static bool parseArrayType(const string& type, string& elementType, int32_t& length) {
    if (type.size() < 5 || type.front() != '[' || type.back() != ']') return false;
    const size_t separator = type.rfind(';');
    if (separator == string::npos || separator <= 1) return false;
    elementType = type.substr(1, separator - 1);
    if (elementType != "i32" && elementType != "bool") return false;

    uint64_t parsedLength = 0;
    const char* begin = type.data() + separator + 1;
    const char* end = type.data() + type.size() - 1;
    const auto parsed = from_chars(begin, end, parsedLength);
    if (parsed.ec != errc() || parsed.ptr != end ||
        parsedLength > static_cast<uint64_t>(numeric_limits<int32_t>::max())) {
        return false;
    }
    length = static_cast<int32_t>(parsedLength);
    return true;
}

static string arrayTypeName(const string& elementType, int32_t length) {
    return "[" + elementType + ";" + to_string(length) + "]";
}

static json* assignmentRoot(json* target) {
    while(target->at("node") == "ParenExpr") target = &target->at("expr");
    if(target->at("node") == "Identifier") return target;
    if(target->at("node") == "IndexExpr") return assignmentRoot(&target->at("array"));
    return nullptr;
}

// Token Reader
class Reader{
    vector<Token> tokens;
    size_t index = 0;
    int consumed = 0;
    
public:
    explicit Reader(const string& path) {
        ifstream stream(path);
        if (!stream) {
            throw runtime_error("cannot open token input: " + path);
        }

        string text;
        int line = 0;
        while (getline(stream, text)) {
            ++line;
            if (!text.empty() && text.back() == '\r') text.pop_back();
            const size_t delimiter = text.find("('");
            if (delimiter == string::npos || text.size() < delimiter + 4 ||
                text.compare(text.size() - 2, 2, "')") != 0) {
                throw runtime_error("malformed token record at line " + to_string(line));
            }
            const size_t valueStart = delimiter + 2;
            const size_t valueEnd = text.size() - 2;
            if (valueEnd < valueStart) {
                throw runtime_error("malformed token record at line " + to_string(line));
            }
            tokens.push_back({
                text.substr(0, delimiter),
                text.substr(valueStart, valueEnd - valueStart)
            });
        }
        if (stream.bad()) {
            throw runtime_error("failed while reading token input: " + path);
        }
        if (tokens.empty() || tokens.back().type != "EOF") {
            throw runtime_error("token input is missing EOF");
        }
    }

    Token peek() const {
        return index < tokens.size() ? tokens[index] : Token{"EOF", ""};
    }
    void advance() {
        if (index < tokens.size()) {
            ++index;
            ++consumed;
        }
    }
    int getnpos() const { return consumed + 1; }
};

class RDP{
    Reader r;
    Token cur; 

    //initially root -> program
    CST* cst;
    json ast;

    //non-terminal
    void record(string name){
        CST* c = new CST();
        c->name = name;
        c->parent = cst;
        c->depth = cst->depth + 1;

        cst->childs.push_back(c);
        cst = c;        
    }

    //terminal
    void record(Token t){
        CST* c = new CST();
        c->token = t;
        c->parent = cst;
        c->depth = cst->depth + 1;
        
        cst->childs.push_back(c);
    }
    void rewind(){
        cst = cst->parent;
    }

public:
    RDP(const string& path) : r(path),cst(new CST){cst->depth = -1; cst->parent=nullptr;};
    ~RDP(){delete cst;}


    void parse(){
        try {
            ast = program();
            
        }catch(...){cst = cst->root(); throw;}
    }

    // copy constructor 를 지정하지않아 & 를 써야함 : vector 때문에 값 복사가 막힘;
    CST& getcst(){
        return *cst;
    }
    json& getast(){
        return ast;
    }

    const json& getast() const{
        return ast;
    }

    int term(string name){
        cur = r.peek();
        
        if(cur.type == name) {
            record(cur);
            r.advance();
            return r.getnpos()-1;
        }
        else throw ParseError(cur, r.getnpos());
    }

    static bool expressionStart(const Token& token){
        static const set<string> types = {
            "INCREMENT", "DECREMENT", "MINUS", "NOT", "ID", "INT",
            "TRUE", "FALSE", "LPAREN", "LBRACKET"
        };
        return types.count(token.type) != 0;
    }

    // non-terminal

    json program(){
        cur = r.peek();
    
        json node = {
            {"node","Program"},
            {"functions", json::array()},
        };
        if(cur.type == "FN"){
            record("program");
        
            while(r.peek().type == "FN") node["functions"].push_back(decl());
            term("EOF");

            rewind();
            return node;
        }
        else if(cur.type == "EOF"){
            record("program");

            term("EOF");

            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
        
    };
    json decl(){
        cur = r.peek();

        if(cur.type == "FN"){
            record("decl"); 

            json node = fnDecl();

            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    };
    json fnDecl(){
        cur = r.peek();

        json node = {
            {"node", "FnDecl"},
            {"name",nullptr},
            {"params",json::array()},
            {"returnType", nullptr},
            {"body",nullptr}
        };

        if(cur.type == "FN"){
            record("fnDecl"); 

            term("FN");
            node["name"] = r.peek().value;
            node["_tokenIndex"] = term("ID");
            term("LPAREN");
            if(r.peek().type == "ID") node["params"] = params();
            term("RPAREN");
            if(r.peek().type == "ARROW"){term("ARROW"); node["returnType"] = type();}
            node["body"] = block();

            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    };
    json params(){
        cur = r.peek();

        json nodes = json::array();
        if(cur.type == "ID"){
            record("params");

            nodes.push_back(param());
            while(r.peek().type == "COMMA"){term("COMMA"); nodes.push_back(param());}
            
            rewind();
            return nodes;
        }   
        else throw ParseError(cur, r.getnpos());
    }

    //param must have type
    json param(){
        cur = r.peek();

        json node = {
            {"node", "Param"},
            {"name", nullptr},
            {"type", nullptr}
        };
        if(cur.type == "ID"){
            record("param");

            node["name"] = r.peek().value;
            node["_tokenIndex"] = term("ID");
            term("COLON");
            node["type"] = type();

            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    }

    string type(){
        cur = r.peek();

        if(cur.type == "I32"){
            record("type");

            term("I32");

            rewind();
            return "i32";
        }
        else if(cur.type == "BOOL"){
            record("type");

            term("BOOL");  

            rewind();
            return "bool";
        }
        else if(cur.type == "LBRACKET"){
            record("type");
            term("LBRACKET");
            const string elementType = type();
            if(elementType != "i32" && elementType != "bool") {
                throw ParseError(r.peek(), r.getnpos(), "array element type must be i32 or bool");
            }
            term("SEMI");
            cur = r.peek();
            uint64_t length = 0;
            const char* begin = cur.value.data();
            const char* end = begin + cur.value.size();
            const auto parsed = from_chars(begin, end, length);
            if(cur.type != "INT" || parsed.ec != errc() || parsed.ptr != end ||
                length > static_cast<uint64_t>(numeric_limits<int32_t>::max())) {
                throw ParseError(cur, r.getnpos(), "array length must be a non-negative i32 literal");
            }
            term("INT");
            term("RBRACKET");
            rewind();
            return arrayTypeName(elementType, static_cast<int32_t>(length));
        }
        else throw ParseError(cur, r.getnpos());
    }

    json block(){
        cur = r.peek();

        json node = {
            {"node", "Block"},
            {"stmts", json::array()},
        };
        if(cur.type == "LBRACE"){
            record("block");

            term("LBRACE");
            cur = r.peek();
            //lookahead of stmt
            while(cur.type == "LET" ||
                    cur.type == "IF" ||
                    cur.type == "FOR" ||
                    cur.type == "WHILE" ||
                    cur.type == "RETURN" ||
                    cur.type == "PRINT" ||
                    cur.type == "BREAK" ||
                    cur.type == "CONTINUE" ||

                    expressionStart(cur) ||
                    cur.type == "LBRACE") 
            {node["stmts"].push_back(stmt()); cur = r.peek();}
            term("RBRACE");

            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    }

    json stmt(){
        cur = r.peek();

        json node;
        if(cur.type == "LET"){
            record("stmt");

            node = letStmt();

            rewind();
            return  node;

        }else if(cur.type == "IF"){
            record("stmt");

            node = ifStmt();

            rewind();
            return  node;

        }else if(cur.type == "WHILE"){
            record("stmt");

            node = whileStmt();

            rewind();
            return  node;

        }else if(cur.type == "FOR"){
            record("stmt");

            node = forStmt();

            rewind();
            return  node;

        }else if(cur.type == "RETURN"){
            record("stmt");

            node = returnStmt();

            rewind();
            return  node;

        }else if(cur.type == "BREAK"){
            record("stmt");

            node = breakStmt();

            rewind();
            return node;

        }else if(cur.type == "CONTINUE"){
            record("stmt");

            node = continueStmt();

            rewind();
            return node;

        }else if(cur.type == "PRINT"){
            record("stmt");

            node = printStmt();

            rewind();
            return  node;
        }else if(expressionStart(cur))
        {
            record("stmt"); 
            node = exprStmt(); 
            rewind(); 
            return node;
        }else if(cur.type == "LBRACE"){
            record("stmt");

            node = block();

            rewind();
            return node;
        }

        else throw ParseError(cur, r.getnpos());
    }
    json letStmt(){
        cur = r.peek();

        json node = {
            {"node", "VarDecl"},
            {"name", nullptr},
            {"mutable", false},
            {"type", nullptr},
            {"init", nullptr}
        };
        if(cur.type == "LET"){
            record("letStmt");
            
            node["_tokenIndex"] = term("LET");
            if(r.peek().type == "MUT") {term("MUT"); node["mutable"] = true;}
            node["name"] = r.peek().value;
            node["_nameTokenIndex"] = term("ID");
            if(r.peek().type == "COLON"){term("COLON"); node["type"] = type();}
            term("ASSIGN");
            node["init"] = expr();
            term("SEMI");

            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    }
    json ifStmt(){
        cur = r.peek();

        if(cur.type == "IF"){
            record("ifStmt");

            json node = {
                {"node", "IfStmt"},
                {"cond", nullptr},
                {"then", nullptr},
                {"else", nullptr}
            };
            node["_tokenIndex"] = term("IF");
            node["cond"] = expr();
            node["then"] = block();
            if(r.peek().type == "ELSE"){
                term("ELSE");
                cur = r.peek();
                if(cur.type == "LBRACE") node["else"] = block();
                else if(cur.type == "IF") node["else"] = ifStmt();
                else throw ParseError(cur, r.getnpos());
            }

            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    }
    json forStmt(){
        cur = r.peek();

        if(cur.type == "FOR"){
            record("forStmt");
            json node = {
                {"node", "ForRangeStmt"},
                {"name", nullptr},
                {"start", nullptr},
                {"end", nullptr},
                {"body", nullptr}
            };
            node["_tokenIndex"] = term("FOR");
            node["name"] = r.peek().value;
            node["_nameTokenIndex"] = term("ID");
            term("IN");
            node["start"] = expr();
            term("RANGE");
            node["end"] = expr();
            node["body"] = block();

            rewind();

            return desugar(node);
        }
        else throw ParseError(cur, r.getnpos());
    }
    json whileStmt(){
        cur = r.peek();

        if(cur.type == "WHILE"){
            record("whileStmt");

            json node = {
                {"node", "WhileStmt"},
                {"cond", nullptr},
                {"body", nullptr}
            };
            node["_tokenIndex"] = term("WHILE");

            node["cond"] = expr();
            node["body"] = block();

            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    }
    json returnStmt(){
        cur = r.peek();

        if(cur.type == "RETURN"){
            record("returnStmt");

            json node = {
                {"node", "ReturnStmt"},
                {"value", nullptr}
            };
            node["_tokenIndex"] = term("RETURN");

            cur = r.peek();
            if(expressionStart(cur))
            {node["value"] = expr();}
            term("SEMI");

            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    }
    json breakStmt(){
        cur = r.peek();
        if(cur.type == "BREAK"){
            record("breakStmt");
            json node = {
                {"node", "BreakStmt"},
                {"_tokenIndex", term("BREAK")}
            };
            term("SEMI");
            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    }
    json continueStmt(){
        cur = r.peek();
        if(cur.type == "CONTINUE"){
            record("continueStmt");
            json node = {
                {"node", "ContinueStmt"},
                {"_tokenIndex", term("CONTINUE")}
            };
            term("SEMI");
            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    }
    json printStmt(){
        cur = r.peek();

        if(cur.type == "PRINT"){
            record("printStmt");

            json node = {
                {"node", "PrintStmt"},
                {"value", nullptr}
            };
            node["_tokenIndex"] = term("PRINT");

            term("LPAREN");
            node["value"] = expr();
            term("RPAREN");
            term("SEMI");

            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    }
    json exprStmt(){
        cur = r.peek();

        if(expressionStart(cur))
        {   
            record("exprStmt");

            json node = {
                {"node", "ExprStmt"},
                {"expr", expr()}
            };
            term("SEMI");

            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());

    }
    
    // 연산자 우선순위 고려
    json expr(){
        cur = r.peek();

        if(expressionStart(cur))
        {
            record("expr");

            json node = assignExpr();

            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    }

    // 우측 결합
    json assignExpr(){
        cur = r.peek();

        if(expressionStart(cur))
        {
            record("assignExpr");

            json target = logicalOrExpr();
            cur = r.peek();
            if(cur.type == "ASSIGN") {
                json node = {
                    {"node", "AssignExpr"},
                    {"_tokenIndex", term("ASSIGN")},
                    {"target", target},
                    {"value", assignExpr()}
                };
                rewind();
                return node;
            }
            static const set<string> compoundAssignments = {
                "PLUS_ASSIGN", "MINUS_ASSIGN", "STAR_ASSIGN", "SLASH_ASSIGN",
                "MOD_ASSIGN", "BIT_AND_ASSIGN", "BIT_OR_ASSIGN", "BIT_XOR_ASSIGN",
                "SHIFT_LEFT_ASSIGN", "SHIFT_RIGHT_ASSIGN"
            };
            if(compoundAssignments.count(cur.type) != 0) {
                json node = {
                    {"node", "CompoundAssignExpr"},
                    {"op", cur.value},
                    {"_tokenIndex", term(cur.type)},
                    {"target", target},
                    {"value", assignExpr()}
                };
                rewind();
                return node;
            }

            rewind();
            return target;
        }
        else throw ParseError(cur, r.getnpos());
    }

    // 아래부터 동일한 우선순위라면, 순서 상관없어서 한번에 들어감.
    // 관례상 좌측 유도로 정함
    json logicalOrExpr(){
        cur = r.peek();

        if(expressionStart(cur))
        {
            record("logicalOrExpr");

            json node = logicalAndExpr();
            while(r.peek().type == "OR") {
                node = {
                    {"node", "BinaryExpr"},
                    {"op", "||"},
                    {"_tokenIndex", term("OR")},
                    {"left", node},
                    {"right", logicalAndExpr()}
                };
            }

            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    }

    json logicalAndExpr(){
        cur = r.peek();

        if(expressionStart(cur))
        {
            record("logicalAndExpr");

            json node = bitwiseOrExpr();
            while(r.peek().type == "AND") {
                node = {
                    {"node", "BinaryExpr"},
                    {"op", "&&"},
                    {"_tokenIndex", term("AND")},
                    {"left", node},
                    {"right", bitwiseOrExpr()}
                };
            }

            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    }

    json bitwiseOrExpr(){
        cur = r.peek();

        if(expressionStart(cur))
        {
            record("bitwiseOrExpr");
            json node = bitwiseXorExpr();
            while(r.peek().type == "BIT_OR") {
                node = {
                    {"node", "BinaryExpr"},
                    {"op", "|"},
                    {"_tokenIndex", term("BIT_OR")},
                    {"left", node},
                    {"right", bitwiseXorExpr()}
                };
            }
            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    }

    json bitwiseXorExpr(){
        cur = r.peek();

        if(expressionStart(cur))
        {
            record("bitwiseXorExpr");
            json node = bitwiseAndExpr();
            while(r.peek().type == "BIT_XOR") {
                node = {
                    {"node", "BinaryExpr"},
                    {"op", "^"},
                    {"_tokenIndex", term("BIT_XOR")},
                    {"left", node},
                    {"right", bitwiseAndExpr()}
                };
            }
            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    }

    json bitwiseAndExpr(){
        cur = r.peek();

        if(expressionStart(cur))
        {
            record("bitwiseAndExpr");
            json node = equalityExpr();
            while(r.peek().type == "BIT_AND") {
                node = {
                    {"node", "BinaryExpr"},
                    {"op", "&"},
                    {"_tokenIndex", term("BIT_AND")},
                    {"left", node},
                    {"right", equalityExpr()}
                };
            }
            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    }

    json equalityExpr(){
        cur = r.peek();

        if(expressionStart(cur))
        {
            record("equalityExpr");

            json node = shiftExpr();
            cur = r.peek();
            while(cur.type == "EQ" || 
                cur.type == "NEQ" ||
                cur.type == "LT" ||
                cur.type == "LE" ||
                cur.type == "GT" ||
                cur.type == "GE")
            {
                node = {
                    {"node", "BinaryExpr"},
                    {"op", cur.value},
                    {"_tokenIndex", term(cur.type)},
                    {"left", node},
                    {"right", shiftExpr()}
                };
                cur = r.peek();
            }

            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    }

    json shiftExpr(){
        cur = r.peek();

        if(expressionStart(cur))
        {
            record("shiftExpr");
            json node = additiveExpr();
            cur = r.peek();
            while(cur.type == "SHIFT_LEFT" || cur.type == "SHIFT_RIGHT") {
                node = {
                    {"node", "BinaryExpr"},
                    {"op", cur.value},
                    {"_tokenIndex", term(cur.type)},
                    {"left", node},
                    {"right", additiveExpr()}
                };
                cur = r.peek();
            }
            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    }

    json additiveExpr(){
        cur = r.peek();

        if(expressionStart(cur))
        {
            record("additiveExpr");

            json node = multiplicativeExpr();
            cur = r.peek();
            while(cur.type == "PLUS" || cur.type == "MINUS")
            {
                node = {
                    {"node", "BinaryExpr"},
                    {"op", cur.value},
                    {"_tokenIndex", term(cur.type)},
                    {"left", node},
                    {"right", multiplicativeExpr()}
                };
                cur = r.peek();
            }

            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    }
    json multiplicativeExpr(){
        cur = r.peek();

        if(expressionStart(cur))
        {
            record("multiplicativeExpr");

            json node = unaryExpr();
            cur = r.peek();
            while(cur.type == "STAR" || cur.type == "SLASH" || cur.type == "MOD")
            {
                node = {
                    {"node", "BinaryExpr"},
                    {"op", cur.value},
                    {"_tokenIndex", term(cur.type)},
                    {"left", node},
                    {"right", unaryExpr()}
                };
                cur = r.peek();
            }

            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    }

    json unaryExpr(){
        cur = r.peek();

        if(cur.type == "INCREMENT" || cur.type == "DECREMENT"){
            record("unaryExpr");
            const string op = cur.value;
            const int tokenIndex = term(cur.type);
            json node = {
                {"node", "IncDecExpr"},
                {"op", op},
                {"prefix", true},
                {"_tokenIndex", tokenIndex},
                {"target", unaryExpr()}
            };
            rewind();
            return node;
        }else if(cur.type == "MINUS"){
            record("unaryExpr");

            const int minusTokenIndex = term("MINUS");
            cur = r.peek();
            if (cur.type == "INT") {
                uint64_t magnitude = 0;
                const char* begin = cur.value.data();
                const char* end = begin + cur.value.size();
                const auto parsed = from_chars(begin, end, magnitude);
                if (parsed.ec == errc() && parsed.ptr == end &&
                    magnitude == static_cast<uint64_t>(numeric_limits<int32_t>::max()) + 1) {
                    json node = {
                        {"node", "IntLiteral"},
                        {"value", numeric_limits<int32_t>::min()},
                        {"_tokenIndex", term("INT")}
                    };
                    rewind();
                    return node;
                }
            }

            json node = {
                {"node", "UnaryExpr"},
                {"op", "-"},
                {"_tokenIndex", minusTokenIndex},
                {"operand", unaryExpr()}
            };

            rewind();
            return node;
        }else if(cur.type == "NOT"){
            record("unaryExpr");

            json node = {
                {"node", "UnaryExpr"},
                {"op", "!"},
                {"_tokenIndex", term("NOT")},
                {"operand", unaryExpr()}
            };

            rewind();
            return node;
        }
        else if(cur.type == "ID" ||
                cur.type == "INT" ||
                cur.type == "TRUE" ||
                cur.type == "FALSE" ||
                cur.type == "LPAREN" ||
                cur.type == "LBRACKET")
        {
            record("unaryExpr");

            json node = primaryExpr();
            cur = r.peek();
            while(true) {
                if(cur.type == "LBRACKET") {
                    const int bracketTokenIndex = term("LBRACKET");
                    json index = expr();
                    term("RBRACKET");
                    node = {
                        {"node", "IndexExpr"},
                        {"_tokenIndex", bracketTokenIndex},
                        {"array", node},
                        {"index", index}
                    };
                    cur = r.peek();
                    continue;
                }
                if(cur.type == "DOT") {
                    const int dotTokenIndex = term("DOT");
                    cur = r.peek();
                    if(cur.type != "ID" || cur.value != "len") {
                        throw ParseError(cur, r.getnpos(), "only array .len() is supported");
                    }
                    term("ID");
                    term("LPAREN");
                    term("RPAREN");
                    node = {
                        {"node", "ArrayLenExpr"},
                        {"_tokenIndex", dotTokenIndex},
                        {"array", node}
                    };
                    cur = r.peek();
                    continue;
                }
                if(cur.type != "INCREMENT" && cur.type != "DECREMENT") break;
                const string op = cur.value;
                const int tokenIndex = term(cur.type);
                node = {
                    {"node", "IncDecExpr"},
                    {"op", op},
                    {"prefix", false},
                    {"_tokenIndex", tokenIndex},
                    {"target", node}
                };
                cur = r.peek();
            }

            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());

    }
    
    json primaryExpr(){
        cur = r.peek();

        if(cur.type == "ID"){
            record("primaryExpr");

            string name = cur.value;
            int tokenIndex = term("ID");
            if(r.peek().type == "LPAREN"){
                json node = {
                    {"node", "CallExpr"},
                    {"name", name},
                    {"_tokenIndex", tokenIndex},
                    {"args", json::array()}
                };
                term("LPAREN");
                cur = r.peek();
                if(expressionStart(cur))
                {
                    node["args"] = args();
                }
                term("RPAREN");

                rewind();
                return node;
            }

            json node = {
                {"node", "Identifier"},
                {"name", name},
                {"_tokenIndex", tokenIndex}
            };
            rewind();
            return node;
        }else if(cur.type == "INT"){
            record("primaryExpr");

            int32_t value = 0;
            const char* begin = cur.value.data();
            const char* end = begin + cur.value.size();
            const auto parsed = from_chars(begin, end, value);
            if (parsed.ec != errc() || parsed.ptr != end) {
                throw ParseError(cur, r.getnpos(),
                                 "integer literal is outside the i32 range");
            }

            json node = {
                {"node", "IntLiteral"},
                {"value", value},
                {"_tokenIndex", term("INT")}
            };

            rewind();
            return node;
        }else if(cur.type == "TRUE"){
            record("primaryExpr");

            term("TRUE");
            json node = {
                {"node", "BoolLiteral"},
                {"value", true}
            };

            rewind();
            return node;
        }else if(cur.type == "FALSE"){
            record("primaryExpr");

            term("FALSE");
            json node = {
                {"node", "BoolLiteral"},
                {"value", false}
            };

            rewind();
            return node;
        }else if(cur.type == "LPAREN"){
            record("primaryExpr");

            term("LPAREN");
            json node = {
                {"node", "ParenExpr"},
                {"expr", expr()}
            };
            term("RPAREN");

            rewind();
            return node;
        }else if(cur.type == "LBRACKET"){
            record("primaryExpr");
            const int tokenIndex = term("LBRACKET");
            json node;
            cur = r.peek();
            if(cur.type == "RBRACKET") {
                node = {
                    {"node", "ArrayLiteral"},
                    {"elements", json::array()},
                    {"_tokenIndex", tokenIndex}
                };
            } else {
                json first = expr();
                if(r.peek().type == "SEMI") {
                    term("SEMI");
                    cur = r.peek();
                    uint64_t length = 0;
                    const char* begin = cur.value.data();
                    const char* end = begin + cur.value.size();
                    const auto parsed = from_chars(begin, end, length);
                    if(cur.type != "INT" || parsed.ec != errc() || parsed.ptr != end ||
                        length > static_cast<uint64_t>(numeric_limits<int32_t>::max())) {
                        throw ParseError(cur, r.getnpos(),
                                         "array repeat count must be a non-negative i32 literal");
                    }
                    term("INT");
                    node = {
                        {"node", "ArrayRepeatExpr"},
                        {"value", first},
                        {"length", static_cast<int32_t>(length)},
                        {"_tokenIndex", tokenIndex}
                    };
                } else {
                    json elements = json::array({first});
                    while(r.peek().type == "COMMA") {
                        term("COMMA");
                        if(r.peek().type == "RBRACKET") break;
                        elements.push_back(expr());
                    }
                    node = {
                        {"node", "ArrayLiteral"},
                        {"elements", elements},
                        {"_tokenIndex", tokenIndex}
                    };
                }
            }
            term("RBRACKET");
            rewind();
            return node;
        }
        else throw ParseError(cur, r.getnpos());
    }
    json args(){
        cur = r.peek();

        if(expressionStart(cur))
        {
            record("args");

            json nodes = json::array();
            nodes.push_back(expr());
            while(r.peek().type == "COMMA"){
                term("COMMA");
                nodes.push_back(expr());
            }

            rewind();
            return nodes;
        }
        else throw ParseError(cur, r.getnpos());

    }

    int forCount = 0;   // RDP 멤버

    json desugar(const json& f){
        if(f.at("node") == "ForRangeStmt"){
            int forTok  = f.at("_tokenIndex");
            int nameTok = f.at("_nameTokenIndex");
            string name = f.at("name");
            string n    = to_string(forCount++);
            string it   = "$it" + n;
            string end  = "$end" + n;
    
            auto ident = [&](const string& id){
                return json{{"node","Identifier"}, {"name",id}, {"_tokenIndex",nameTok}};
            };
            auto var = [&](const string& id, bool mut, const json& init){
                return json{{"node","VarDecl"}, {"name",id}, {"mutable",mut}, {"type",nullptr},
                            {"init",init}, {"_tokenIndex",forTok}, {"_nameTokenIndex",nameTok}};
            };
            auto binary = [&](const string& op, const json& lhs, const json& rhs){
                return json{{"node","BinaryExpr"}, {"op",op}, {"left",lhs}, {"right",rhs},
                            {"_tokenIndex",forTok}};
            };
    
            json one = {{"node","IntLiteral"}, {"value",1}, {"_tokenIndex",forTok}};
            json assign = {{"node","AssignExpr"}, {"target",ident(it)},
                        {"value",binary("+", ident(it), one)}, {"_tokenIndex",forTok}};
            json step = {{"node","ExprStmt"}, {"expr",assign}, {"_tokenIndex",forTok}};
    
            json body = {{"node","Block"}, {"stmts", json::array({
                var(name, false, ident(it)), f.at("body"), step
            })}};
            json loop = {{"node","WhileStmt"}, {"cond",binary("<", ident(it), ident(end))},
                        {"body",body}, {"_continueBefore",2}, {"_tokenIndex",forTok}};
    
            return {{"node","Block"}, {"stmts", json::array({
                var(it, true, f.at("start")), var(end, false, f.at("end")), loop
            })}};
        }
        // if(f.at[""])
        else throw ParseError({"UNREACHABLE","while Desugar"}, f.at("_tokenIndex"));

    }

};


class SymbolTable{
public:
    struct Variable{
        string type;
        bool isMutable;
        int id;
    };

    struct Function{
        vector<string> parameterTypes;
        string returnType;
    };
    struct Scope {
        map<string, Variable> variables;
    };

private:
    vector<Scope> scopes;
    int nextVariableID = 0;

public:
    map<string, Function> functions;

    SymbolTable(){scopes.push_back(Scope{});}
    void resetVariableIDs() { nextVariableID = 0; }
    void pushScope(){
        scopes.push_back(Scope{});
    }
    void popScope(){
        if(scopes.empty()) throw logic_error("cannot pop an empty symbol scope");
        scopes.pop_back();
    }

    //Variable, Argument
    pair<int,bool> insertVar(const string& name, const string& type, bool isMutable){
        const int id = nextVariableID;
        const bool inserted = scopes.back().variables.emplace(
            name, Variable{type, isMutable, id}).second;
        if (inserted) ++nextVariableID;
        return {id, inserted};
    }
    //Global Function 

    bool insertFunc(const string& name, const vector<string>& paramtypes,const string& rettype){
        bool res = functions.emplace(name,Function{paramtypes, rettype}).second;
        return res;
    }

    const Variable* findVariable(const string& name) const{
        for(auto scope = scopes.rbegin(); scope != scopes.rend(); ++scope){
            auto symbol = scope->variables.find(name);
            if(symbol != scope->variables.end()) return &symbol->second;
        }
        return nullptr;
    }

    int getLastID() const {
        return nextVariableID - 1;
    }
};

class semanticAnalyzer{
    json& ast;
    SymbolTable st;
    stringstream log; // only record declare & use
    int d = 0;
    int loopDepth = 0;
    string activeFunctionName;
    string* activeExpectedReturnType = nullptr;
    vector<string> returnTypes;


    [[noreturn]] void fail(int tokenIndex, const string& code) const{
        throw SemanticError{tokenIndex, code};
    }

    [[noreturn]] void fail(const json& node, const string& code) const{
        fail(node.value("_tokenIndex", -1), code);
    }

    static void collectCalls(const json& node, set<string>& calls) {
        if (node.is_object()) {
            if (node.value("node", string()) == "CallExpr") {
                calls.insert(node.at("name").get<string>());
            }
            for (const auto& [key, child] : node.items()) {
                collectCalls(child, calls);
            }
        } else if (node.is_array()) {
            for (const json& child : node) {
                collectCalls(child, calls);
            }
        }
    }

    void recdepth(){
        for(int i = 0; i < d; i++) log << "  ";
    }
    //insertVar and record
    int registerVariable(
        const string& name,
        const string& type,
        bool isMutable,
        int nameTokenIndex,
        const string& kind
    ){
        auto res = st.insertVar(name,type,isMutable);
        if(!res.second) fail(nameTokenIndex,"DUPLICATE var " + name);
        
        recdepth();
        log << "declare ";
        if(isMutable && kind != "(param)") log << "mut ";
        log << name << " #" << res.first << " : " << type << ' ' << kind << '\n';
        return res.first;
    }

    void declareLocal(json& decl, const string& initType = ""){
        if (initType == ""){
            const string& t = typeFromJson(decl["type"]);
            decl["id"] = registerVariable(decl["name"],t,decl["mutable"],decl["_nameTokenIndex"],"(let)");
        }else{
            decl["id"] = registerVariable(decl["name"],initType,decl["mutable"],decl["_nameTokenIndex"],"(let)");
        }
    }
    void declareParameter(json& param){
        param["id"] = registerVariable(param["name"],param["type"],true,param["_tokenIndex"],"(param)");
    }

    //Node : FnDecl
    string declareFunction(json& function){
        string name = function["name"];
        vector<string> paramtypes;
        string rettype = typeFromJson(function["returnType"]);
        string l = name;
        l += '(';
        for(const json& param : function["params"]) paramtypes.push_back(param["type"]);
        for(auto pat : paramtypes) l += pat + ", ";
        if(l.back() == ' ') {
            l.pop_back();
            l.pop_back();
        }
        l += ')';
        if(rettype != "") l += " -> " + rettype;
        bool res = st.insertFunc(name,paramtypes,rettype);
        if(!res) fail(function,"DUPLICATE fn " + name);
        return l;
    }


    const SymbolTable::Variable& lookupVariable(const string& name, int tokenIndex) const{
        const SymbolTable::Variable* variable = st.findVariable(name);
        if(variable == nullptr) fail(tokenIndex, "UNDECLARED_VAR " + name);
        return *variable; 
    }
    // const SymbolTable::Function& lookupFunction(const string& name, int tokenIndex) const{
    //     auto iter = st.functions.find(name);
    //     if(iter == st.functions.end()) fail(tokenIndex, "UNDECLARED_FUNC " + name);
    //     return (*iter).second; 
    // }

    void registerFunctions(){
        string l = "functions: ";
        bool noMain = true;
        for(json& function : ast["functions"]){
            const string& name = function["name"];
            vector<string> paramtypes;
            if(name == "main") noMain = false;
            l += declareFunction(function) + ", ";
        }
        if(noMain) fail(1, "NO_MAIN");
        
        if(l.back() == ' ') {
            l.pop_back();
            l.pop_back();
        }
        log  << l << '\n';
    }

    void analyzeFunction(json& function){
        const string& name =  function["name"];
        activeFunctionName = name;
        log << "fn " << name << '\n';
        string& expectedReturnType = st.functions[name].returnType;
        const bool hasDeclaredReturnType = !function["returnType"].is_null();
        st.resetVariableIDs();
        returnTypes.clear();
        loopDepth = 0;
        activeExpectedReturnType = hasDeclaredReturnType ? &expectedReturnType : nullptr;
        st.pushScope();
        ++d;
        for(json& param : function["params"]){
            declareParameter(param);
        }
        st.pushScope();
        string returnType = analyzeBlock(function["body"],false);
        function["maxID"] = st.getLastID();
        st.popScope();
        st.popScope();

        if (hasDeclaredReturnType) {
            if (returnType == "") fail(function, "MISSING_RETURN");
            if (returnType != expectedReturnType) {
                fail(function, "TYPE_MISMATCH return type");
            }
        } else if (!returnTypes.empty()) {
            expectedReturnType = returnTypes.front();
            for (const string& returnedType : returnTypes) {
                if (returnedType != expectedReturnType) {
                    fail(function, "TYPE_MISMATCH return type");
                }
            }
        }
        function["returnType"] = typeToJson(expectedReturnType);
        activeExpectedReturnType = nullptr;
        activeFunctionName.clear();
        --d;

    }

    string analyzeBlock(json& block, bool createScope){
        
        if(createScope) {
            st.pushScope();
            ++d;
        }

        string statementReturns;
        string t;
        for(json& statement : block["stmts"]){
            t = analyzeStatement(statement);
            if(statementReturns != "" && statementReturns != t) {
                fail(statement, "TYPE_MISMATCH return type");
            }
            statementReturns = t;
        }
        if(createScope) {
            st.popScope();
            --d;
        }
        return statementReturns;
    }

    string analyzeStatement(json& statement){
        string kind = statement["node"];
        if(kind == "VarDecl"){
            const string declaredType = typeFromJson(statement["type"]);
            const string initType = analyzeExpression(statement["init"], declaredType);
            if (initType == "") fail(statement, "TYPE_MISMATCH");
            if (!declaredType.empty() && declaredType != initType) {
                fail(statement, "TYPE_MISMATCH variable initializer");
            }
            const string variableType = declaredType.empty() ? initType : declaredType;
            string elementType;
            int32_t arrayLength = 0;
            if (declaredType.empty() && parseArrayType(variableType, elementType, arrayLength)) {
                statement["type"] = variableType;
            }
            declareLocal(statement, variableType);
            return "";
        }
        if(kind == "IfStmt"){
            if(analyzeExpression(statement["cond"]) != "bool") fail(statement, "TYPE_MISMATCH condition");
            string thenReturns = analyzeBlock(statement["then"], true);
            if(statement["else"].is_null()) return ""; // it may no return

            json& el = statement["else"];
            string elseReturns;
            string kind = el["node"];
            if(kind == "Block"){
                elseReturns = analyzeBlock(el, true);
            }
            else if(kind == "IfStmt"){
                elseReturns = analyzeStatement(el);
            }
            if(thenReturns == "" || elseReturns == "") return ""; //it may no return
            if(thenReturns != elseReturns) fail(statement, "TYPE_MISMATCH return type");
            return thenReturns;
        }
            
        if(kind == "WhileStmt"){
            if(analyzeExpression(statement["cond"]) != "bool") fail(statement, "TYPE_MISMATCH");
            ++loopDepth;
            string bodyReturns = analyzeBlock(statement["body"], true);
            --loopDepth;
            return ""; // it may no return
        }
        if(kind == "BreakStmt" || kind == "ContinueStmt"){
            if(loopDepth == 0) {
                fail(statement, kind == "BreakStmt" ? "BREAK_OUTSIDE_LOOP" : "CONTINUE_OUTSIDE_LOOP");
            }
            return "";
        }
        if(kind == "ReturnStmt"){
            json& value = statement["value"];
            string returnType;
            if (!value.is_null()) {
                const string expectedType = activeExpectedReturnType == nullptr
                    ? "" : *activeExpectedReturnType;
                returnType = analyzeExpression(value, expectedType);
                if (returnType.empty()) fail(statement, "TYPE_MISMATCH return type");
            }
            if (activeExpectedReturnType != nullptr &&
                returnType != *activeExpectedReturnType) {
                fail(statement, "TYPE_MISMATCH return type");
            }
            returnTypes.push_back(returnType);
            return returnType;
        }
        if(kind == "PrintStmt"){
            if (analyzeExpression(statement.at("value")) == "") {
                fail(statement.at("value"), "TYPE_MISMATCH print expression");
            }
            return "";
        }
        if(kind == "ExprStmt"){
            analyzeExpression(statement.at("expr"));
            return "";
        }
        if(kind == "Block"){
            analyzeBlock(statement,true);
            return "";
        }
        fail(statement, "[UNREACHABLE] Not stmt kind of "+kind);
    }

    string analyzeExpression(json& expression, const string& expectedType = ""){
        string kind = expression["node"];
        if(kind == "IntLiteral") {return expression["type"] = "i32";}
        if(kind == "BoolLiteral") {return expression["type"] = "bool";}
        if(kind == "Identifier"){
            const string& name = expression["name"];
            auto var = lookupVariable(name, expression["_tokenIndex"]);
            expression["decl"] = var.id;
            recdepth();
            log << "use " << name << " (token " << expression["_tokenIndex"] << ") -> #" << var.id << '\n';
            return expression["type"] = var.type; // Var 은 선언=초기화 -> type 이 항상 존재
        }
        if(kind == "ParenExpr") {
            return expression["type"] = analyzeExpression(expression["expr"], expectedType);
        }
        if(kind == "ArrayLiteral"){
            json& elements = expression["elements"];
            string expectedElementType;
            int32_t expectedLength = 0;
            const bool hasExpectedArray =
                parseArrayType(expectedType, expectedElementType, expectedLength);
            if(!expectedType.empty() && !hasExpectedArray) {
                fail(expression, "TYPE_MISMATCH array initializer");
            }
            if(elements.empty()) {
                if(!hasExpectedArray) fail(expression, "cannot infer empty array type");
                return expression["type"] = expectedType;
            }

            string elementType;
            for(json& element : elements) {
                const string currentType = analyzeExpression(
                    element, hasExpectedArray ? expectedElementType : "");
                if(currentType.empty()) fail(element, "TYPE_MISMATCH array element");
                if(elementType.empty()) elementType = currentType;
                else if(elementType != currentType) fail(element, "TYPE_MISMATCH array element");
            }
            if(hasExpectedArray &&
                (expectedElementType != elementType ||
                 expectedLength != static_cast<int32_t>(elements.size()))) {
                fail(expression, "TYPE_MISMATCH array length or element type");
            }
            return expression["type"] =
                arrayTypeName(elementType, static_cast<int32_t>(elements.size()));
        }
        if(kind == "ArrayRepeatExpr"){
            string expectedElementType;
            int32_t expectedLength = 0;
            const bool hasExpectedArray =
                parseArrayType(expectedType, expectedElementType, expectedLength);
            if(!expectedType.empty() && !hasExpectedArray) {
                fail(expression, "TYPE_MISMATCH array initializer");
            }
            const string elementType = analyzeExpression(
                expression["value"], hasExpectedArray ? expectedElementType : "");
            if(elementType.empty()) fail(expression, "TYPE_MISMATCH array element");
            const int32_t length = expression.at("length").get<int32_t>();
            if(hasExpectedArray &&
                (expectedElementType != elementType || expectedLength != length)) {
                fail(expression, "TYPE_MISMATCH array length or element type");
            }
            return expression["type"] = arrayTypeName(elementType, length);
        }
        if(kind == "IndexExpr"){
            const string arrayType = analyzeExpression(expression["array"]);
            if(analyzeExpression(expression["index"]) != "i32") {
                fail(expression, "TYPE_MISMATCH array index");
            }
            string elementType;
            int32_t length = 0;
            if(!parseArrayType(arrayType, elementType, length)) {
                fail(expression, "TYPE_MISMATCH indexing a non-array");
            }
            return expression["type"] = elementType;
        }
        if(kind == "ArrayLenExpr"){
            const string arrayType = analyzeExpression(expression["array"]);
            string elementType;
            int32_t length = 0;
            if(!parseArrayType(arrayType, elementType, length)) {
                fail(expression, "TYPE_MISMATCH .len() on a non-array");
            }
            return expression["type"] = "i32";
        }
        if(kind == "CallExpr"){
            const string name = expression["name"];
            auto function = st.functions.find(name);
            if(function == st.functions.end()){
                if(st.findVariable(name) == nullptr) fail(expression, "UNDECLARED_FUNC");
                else fail(expression, "NOT_A_FUNCTION");
            } 

            json& arguments = expression["args"];
            int cnt = arguments.size();
            int expectedcnt = function->second.parameterTypes.size();

            if(cnt > expectedcnt) fail(expression, "too many args");
            else if(cnt < expectedcnt) fail(expression, "few args");
            
            for (size_t i = 0; i < cnt; ++i){
                if(function->second.parameterTypes[i] !=
                    analyzeExpression(arguments[i], function->second.parameterTypes[i]))
                    fail(expression, "TYPE_MISMATCH");
            }
            const string& rettyp = function->second.returnType;
            if (rettyp.empty() && name == activeFunctionName) {
                fail(expression, "recursive return type cannot be inferred; add an explicit return type");
            }
            expression["type"] = typeToJson(rettyp); // may no return
            return rettyp;
        }
        if(kind == "UnaryExpr"){
            const string op = expression["op"];
            string operandType = analyzeExpression(expression["operand"]);
            if(op == "-"){
                if(operandType != "i32") fail(expression, "TYPE_MISMATCH");
                return expression["type"] = "i32";
            }
            if(op == "!"){
                if(operandType != "bool") fail(expression, "TYPE_MISMATCH");
                return expression["type"] = "bool";
            }
        }
        if(kind == "BinaryExpr"){
            const string op = expression["op"];
            string leftType = analyzeExpression(expression["left"]);
            string rightType = analyzeExpression(expression["right"]);
            
            //for checking chained comparison
            auto iscompare = [&](const json& expr){
                return expr["node"] == "BinaryExpr" && 
                    ((expr["op"] == "==") || (expr["op"] == "!=") ||
                    (expr["op"] == "<") || (expr["op"] == "<=") ||
                    (expr["op"] == ">") || (expr["op"] == ">="));
            };

            if(iscompare(expression) && iscompare(expression["left"])) fail(expression["left"],"CHAINED_COMPARISON");

            if(leftType == "" || rightType == ""){
                fail(expression, "TYPE_MISMATCH");
            }
            if(op == "+" || op ==  "-" || op == "*" || op == "/" || op == "%"){
                if(leftType != "i32" || rightType != "i32") fail(expression, "TYPE_MISMATCH");
                return expression["type"] = "i32";
            }
            if(op == "&" || op == "|" || op == "^" || op == "<<" || op == ">>"){
                if(leftType != "i32" || rightType != "i32") fail(expression, "TYPE_MISMATCH");
                return expression["type"] = "i32";
            }
            if(op == "&&" || op == "||"){
                if(leftType != "bool" || rightType != "bool") fail(expression, "TYPE_MISMATCH");                
                return expression["type"] = "bool";
            }
            if(op == "==" || op == "!="){
                if(leftType != rightType) fail(expression, "TYPE_MISMATCH");
                return expression["type"] = "bool";
            }
            if(op == "<" || op == "<=" || op == ">" || op == ">="){
                if(leftType != "i32" || rightType != "i32") fail(expression, "TYPE_MISMATCH");
                return expression["type"] = "bool";
            }
        }
        if(kind == "AssignExpr"){
            const string targetType = analyzeExpression(expression["target"]);
            json* target = assignmentRoot(&expression["target"]);
            if(target == nullptr) fail(expression["target"], "INVALID_ASSIGN");
            const SymbolTable::Variable& variable = lookupVariable(
                target->at("name"), target->at("_tokenIndex"));
            if(!variable.isMutable) {
                fail(*target, "IMMUTABLE_ASSIGN " + target->at("name").get<string>());
            }

            const string valueType = analyzeExpression(expression.at("value"), targetType);
            if(valueType == "" || valueType != targetType) fail(expression, "TYPE_MISMATCH");
            return expression["type"] = targetType;
        }
        if(kind == "CompoundAssignExpr"){
            const string targetType = analyzeExpression(expression["target"]);
            json* target = assignmentRoot(&expression["target"]);
            if(target == nullptr) fail(expression["target"], "INVALID_ASSIGN");

            const SymbolTable::Variable& variable =
                lookupVariable(target->at("name"), target->at("_tokenIndex"));
            if(!variable.isMutable) {
                fail(*target, "IMMUTABLE_ASSIGN " + target->at("name").get<string>());
            }
            const string valueType = analyzeExpression(expression["value"], "i32");
            if(targetType != "i32" || valueType != "i32") {
                fail(expression, "TYPE_MISMATCH");
            }
            return expression["type"] = "i32";
        }
        if(kind == "IncDecExpr"){
            const string targetType = analyzeExpression(expression["target"]);
            json* target = assignmentRoot(&expression["target"]);
            if(target == nullptr) fail(expression["target"], "INVALID_ASSIGN");

            const SymbolTable::Variable& variable =
                lookupVariable(target->at("name"), target->at("_tokenIndex"));
            if(!variable.isMutable) {
                fail(*target, "IMMUTABLE_ASSIGN " + target->at("name").get<string>());
            }
            if(targetType != "i32") fail(expression, "TYPE_MISMATCH");
            return expression["type"] = "i32";
        }
        fail(expression, "[UNREACHABLE] Not expr kind of " + kind);
    }

public:
    explicit semanticAnalyzer(json& program) : ast(program){}

    void process(){
        Program();
    }

    void Program(){
        registerFunctions();
        map<string, json*> declarations;
        for (json& function : ast["functions"]) {
            declarations.emplace(function.at("name").get<string>(), &function);
        }

        set<string> visiting, analyzed;
        function<void(json&)> analyzeInDependencyOrder = [&](json& function) {
            const string name = function.at("name").get<string>();
            if (analyzed.count(name) != 0 || !visiting.insert(name).second) return;

            set<string> calls;
            collectCalls(function.at("body"), calls);
            for (const string& callee : calls) {
                const auto declaration = declarations.find(callee);
                if (declaration != declarations.end()) {
                    analyzeInDependencyOrder(*declaration->second);
                }
            }

            visiting.erase(name);
            analyzeFunction(function);
            analyzed.insert(name);
        };
        for (json& function : ast["functions"]) {
            analyzeInDependencyOrder(function);
        }
    }
    string getlog(){
        return log.str();
    }

};


void removeTokenInfo(json& value) {
    if (value.is_object()) {
        value.erase("_tokenIndex");
        value.erase("_nameTokenIndex");
        for (auto& [key, child] : value.items()) {
            removeTokenInfo(child);
        }
    } else if (value.is_array()) {
        for (auto& child : value) {
            removeTokenInfo(child);
        }
    }
}

int main(int argc, char* argv[]){

    if(argc != 4){
        cerr << "Usage: " << argv[0] << " tokenfile logfile jsonfile\n";
        return 1;
    }

    ofstream logf(argv[2]);
    if (!logf) {
        cerr << "cannot open log file: " << argv[2] << '\n';
        return 1;
    }
    unique_ptr<RDP> rdp;
    unique_ptr<semanticAnalyzer> analyzer;
    ofstream astf;
    try{
        rdp = make_unique<RDP>(argv[1]);
        rdp->parse();
        logf << rdp->getcst();
        logf << "ACCEPT\n";

        json& ast = rdp->getast();
        analyzer = make_unique<semanticAnalyzer>(ast);
        analyzer->process();

        logf << analyzer->getlog();
        logf << "OK\n";

        // removeTokenInfo(ast);
        astf.open(argv[3], ios::out | ios::trunc);
        if (!astf) {
            throw runtime_error("cannot open AST output: " + string(argv[3]));
        }
        astf << ast.dump(2) << '\n';
        astf.flush();
        if (!astf) {
            throw runtime_error("failed while writing AST output: " + string(argv[3]));
        }

    }catch(ParseError& e){
        if (rdp) logf << rdp->getcst();
        logf << e << '\n';
        cerr << "[Parse] " << e << '\n';
        return 1;
    }catch(SemanticError& e){
        // astf << rdp.getast().dump(2);
        if (analyzer) logf << analyzer->getlog();
        logf << e << '\n';
        cerr << "[Semantic Analyze] " << e << '\n';
        return 1;
    }catch(exception& e){
        if (analyzer) logf << analyzer->getlog();
        logf << e.what() << '\n';
        cerr << "[ERROR while AST gen] " << e.what() << '\n';
        return 1;
    }
    return 0;
}