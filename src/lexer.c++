#include <iostream>
#include <vector>
#include <string>
#include <fstream>
#include <sstream>
#include <utility>
using namespace std;

enum class TokenType {
    FN,
    LET,
    MUT,
    IF,
    ELSE,
    WHILE,
    RETURN,
    PRINT,

    I32,
    BOOL,
    TRUE,
    FALSE,

    IDENTIFIER,
    NUMBER,

    ARROW,          // ->
    EQ,             // ==
    NEQ,            // !=
    LE,             // <=
    GE,             // >=
    LT,             // <
    GT,             // >
    AND,            // &&
    OR,             // ||

    ASSIGN,         // =
    PLUS,
    MINUS,
    STAR,
    SLASH,
    NOT,

    LPAREN,
    RPAREN,
    LBRACE,
    RBRACE,
    COMMA,
    COLON,
    SEMICOLON,

    WHITESPACE,
    COMMENT,

    END,
    MISMATCH,


    PREFIX_AND,
    PREFIX_OR
};

struct Token {
    TokenType type;
    string value;
};

// x 전체가 하나의 token으로 인정되는지 검사

/* REGEX -> NFA -> DFA 를 구현해야하지만
    if 문들은 final state 를 구현;
    모든 종류의 토큰들이 accept 만 된다면 우선순위 및 Longest length match 는 구현됐으므로 올바른 토큰으로 매칭된다.
*/
// dead configuration -> mismatch; prefix 검사 해야함

Token match(const string& x) {

    // keyword
    if (x == "fn")     return {TokenType::FN, x};
    if (x == "let")    return {TokenType::LET, x};
    if (x == "mut")    return {TokenType::MUT, x};
    if (x == "if")     return {TokenType::IF, x};
    if (x == "else")   return {TokenType::ELSE, x};
    if (x == "while")  return {TokenType::WHILE, x};
    if (x == "return") return {TokenType::RETURN, x};
    if (x == "print")  return {TokenType::PRINT, x};

    if (x == "i32")    return {TokenType::I32, x};
    if (x == "bool")   return {TokenType::BOOL, x};
    if (x == "true")   return {TokenType::TRUE, x};
    if (x == "false")  return {TokenType::FALSE, x};


    // identifier
    if (!x.empty()) {

        if (isalpha(static_cast<unsigned char>(x[0])) || x[0] == '_') {

            for (size_t i = 1; i < x.size(); i++) {
                if (!isalnum(static_cast<unsigned char>(x[i])) && x[i] != '_')
                    return {TokenType::MISMATCH, x};
            }

            return {TokenType::IDENTIFIER, x};
        }
    }


    // number
    if (!x.empty()) {

        bool valid = true;

        for (char c : x) {
            if (!isdigit(static_cast<unsigned char>(c))) {
                valid = false;
                break;
            }
        }

        if (valid)
            return {TokenType::NUMBER, x};
    }


    // operators

    if (x == "->") return {TokenType::ARROW, x};

    if (x == "==") return {TokenType::EQ, x};
    if (x == "!=") return {TokenType::NEQ, x};
    if (x == "<=") return {TokenType::LE, x};
    if (x == ">=") return {TokenType::GE, x};

    if (x == "<")  return {TokenType::LT, x};
    if (x == ">")  return {TokenType::GT, x};

    if (x == "&") return {TokenType::PREFIX_AND, x};
    if (x == "|") return {TokenType::PREFIX_OR, x};
    if (x == "&&") return {TokenType::AND, x};
    if (x == "||") return {TokenType::OR, x};

    if (x == "=")  return {TokenType::ASSIGN, x};
    if (x == "+")  return {TokenType::PLUS, x};
    if (x == "-")  return {TokenType::MINUS, x};
    if (x == "*")  return {TokenType::STAR, x};
    if (x == "/")  return {TokenType::SLASH, x};
    if (x == "!")  return {TokenType::NOT, x};


    // punctuation

    if (x == "(") return {TokenType::LPAREN, x};
    if (x == ")") return {TokenType::RPAREN, x};
    if (x == "{") return {TokenType::LBRACE, x};
    if (x == "}") return {TokenType::RBRACE, x};

    if (x == ",") return {TokenType::COMMA, x};
    if (x == ":") return {TokenType::COLON, x};
    if (x == ";") return {TokenType::SEMICOLON, x};


    // whitespace

    if (!x.empty()) {

        bool valid = true;

        for (char c : x) {
            if (!isspace(static_cast<unsigned char>(c))) {
                valid = false;
                break;
            }
        }

        if (valid)
            return {TokenType::WHITESPACE, x};
    }
    if(x.size() >= 2 && x[0] == '/' && x[1] == '/' && x.back() != '\n') return { TokenType::COMMENT, x};

    return {TokenType::MISMATCH, x};
}

vector<Token> lex(const string& Program) {

    vector<Token> tokens;
    size_t i = 0;

    while (i < Program.size()) {
        const unsigned char ch = static_cast<unsigned char>(Program[i]);
        if (isspace(ch)) {
            ++i;
            continue;
        }

        if (Program[i] == '/' && i + 1 < Program.size() &&
            Program[i + 1] == '/') {
            while (i < Program.size() && Program[i] != '\n') ++i;
            continue;
        }

        if (isalpha(ch) || Program[i] == '_') {
            const size_t start = i++;
            while (i < Program.size()) {
                const unsigned char next =
                    static_cast<unsigned char>(Program[i]);
                if (!isalnum(next) && Program[i] != '_') break;
                ++i;
            }
            tokens.push_back(match(Program.substr(start, i - start)));
            continue;
        }

        if (isdigit(ch)) {
            const size_t start = i++;
            while (i < Program.size() &&
                   isdigit(static_cast<unsigned char>(Program[i]))) {
                ++i;
            }
            tokens.push_back({TokenType::NUMBER,
                              Program.substr(start, i - start)});
            continue;
        }

        if (i + 1 < Program.size()) {
            Token twoCharacter = match(Program.substr(i, 2));
            if (twoCharacter.type != TokenType::MISMATCH) {
                tokens.push_back(std::move(twoCharacter));
                i += 2;
                continue;
            }
        }

        Token oneCharacter = match(Program.substr(i, 1));
        if (oneCharacter.type == TokenType::MISMATCH) {
            throw pair<size_t, char>{i, Program[i]};
        }
        tokens.push_back(std::move(oneCharacter));
        ++i;
    }

    tokens.push_back({TokenType::END, ""});

    return tokens;
}

constexpr const char* tokenTypeName(TokenType type) {
    switch (type) {
        case TokenType::FN:         return "FN";
        case TokenType::LET:        return "LET";
        case TokenType::MUT:        return "MUT";
        case TokenType::IF:         return "IF";
        case TokenType::ELSE:       return "ELSE";
        case TokenType::WHILE:      return "WHILE";
        case TokenType::RETURN:     return "RETURN";
        case TokenType::PRINT:      return "PRINT";

        case TokenType::I32:        return "I32";
        case TokenType::BOOL:       return "BOOL";
        case TokenType::TRUE:       return "TRUE";
        case TokenType::FALSE:      return "FALSE";

        case TokenType::IDENTIFIER: return "ID";
        case TokenType::NUMBER:     return "INT";

        case TokenType::ARROW:      return "ARROW";
        case TokenType::EQ:         return "EQ";
        case TokenType::NEQ:        return "NEQ";
        case TokenType::LE:         return "LE";
        case TokenType::GE:         return "GE";
        case TokenType::LT:         return "LT";
        case TokenType::GT:         return "GT";
        case TokenType::AND:        return "AND";
        case TokenType::OR:         return "OR";

        case TokenType::ASSIGN:     return "ASSIGN";
        case TokenType::PLUS:       return "PLUS";
        case TokenType::MINUS:      return "MINUS";
        case TokenType::STAR:       return "STAR";
        case TokenType::SLASH:      return "SLASH";
        case TokenType::NOT:        return "NOT";

        case TokenType::LPAREN:     return "LPAREN";
        case TokenType::RPAREN:     return "RPAREN";
        case TokenType::LBRACE:     return "LBRACE";
        case TokenType::RBRACE:     return "RBRACE";
        case TokenType::COMMA:      return "COMMA";
        case TokenType::COLON:      return "COLON";
        case TokenType::SEMICOLON:  return "SEMI";

        case TokenType::WHITESPACE: return "WHITESPACE";
        case TokenType::COMMENT:    return "COMMENT";
        
        case TokenType::END:        return "EOF";
        case TokenType::MISMATCH:   return "MISMATCH";
        // PREFIXES
        case TokenType::PREFIX_AND:   return "MISMATCH";
        case TokenType::PREFIX_OR:   return "MISMATCH";

    }

    return "UNKNOWN";
}

int main(int argc, char* argv[]){
    if (argc != 4) {
        cerr << "Usage: " << argv[0]
             << " <input.mrs> <log.log> <tokens.txt>\n";
        return 1;
    }

    ifstream fin(argv[1], ios::binary);
    ofstream logf(argv[2]);
    if (!fin) {
        cerr << "[Lexer] cannot open input file: " << argv[1] << '\n';
        return 1;
    }
    if (!logf) {
        cerr << "[Lexer] cannot open log file: " << argv[2] << '\n';
        return 1;
    }

    string Program;

    stringstream ss;
    ss << fin.rdbuf();
    Program = ss.str();

    vector<Token> tokens;
    try{
       tokens = lex(Program);
    }
    catch (const pair<size_t, char>& e){
        string msg = "ERROR at " + to_string(e.first) + ": " + "ERROR_CHAR('" + e.second + "')\n";
        cerr << "[Lexer] " << msg;
        logf << msg;
        return 1;
    }

    ofstream fout(argv[3], ios::trunc);
    if (!fout) {
        const string message = "[Lexer] cannot open token output: " +
                               string(argv[3]) + '\n';
        cerr << message;
        logf << message;
        return 1;
    }
    
    for (const auto& t : tokens) {
        fout << tokenTypeName(t.type)
            << "('"
            << t.value
            << "')\n";
    }
    if (!fout) {
        cerr << "[Lexer] failed to write token output: " << argv[3] << '\n';
        return 1;
    }
    return 0;
}