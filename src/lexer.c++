#include <iostream>
#include <vector>
#include <string>
#include <fstream>
#include <sstream>
#include <cctype>
#include <utility>
using namespace std;

enum class TokenType {
    FN,
    LET,
    MUT,
    IF,
    ELSE,
    FOR,
    IN,
    WHILE,
    RETURN,
    PRINT,
    BREAK,
    CONTINUE,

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
    RANGE,          // ..
    LT,             // <
    GT,             // >
    AND,            // &&
    OR,             // ||
    BIT_AND,        // &
    BIT_OR,         // |
    BIT_XOR,        // ^
    SHIFT_LEFT,     // <<
    SHIFT_RIGHT,    // >>
    INCREMENT,      // ++
    DECREMENT,      // --
    PLUS_ASSIGN,    // +=
    MINUS_ASSIGN,   // -=
    STAR_ASSIGN,    // *=
    SLASH_ASSIGN,   // /=
    MOD_ASSIGN,     // %=
    BIT_AND_ASSIGN, // &=
    BIT_OR_ASSIGN,  // |=
    BIT_XOR_ASSIGN, // ^=
    SHIFT_LEFT_ASSIGN,  // <<=
    SHIFT_RIGHT_ASSIGN, // >>=

    ASSIGN,         // =
    PLUS,
    MINUS,
    STAR,
    SLASH,
    MOD,
    NOT,

    LPAREN,
    RPAREN,
    LBRACKET,
    RBRACKET,
    LBRACE,
    RBRACE,
    COMMA,
    COLON,
    SEMICOLON,

    WHITESPACE,
    COMMENT,

    END,
    MISMATCH,

    DOT
};

struct Token {
    TokenType type;
    string value;
};

Token match(const string& x) {

    // keyword
    if (x == "fn")     return {TokenType::FN, x};
    if (x == "let")    return {TokenType::LET, x};
    if (x == "mut")    return {TokenType::MUT, x};
    if (x == "if")     return {TokenType::IF, x};
    if (x == "else")   return {TokenType::ELSE, x};
    if (x == "for")    return {TokenType::FOR, x};
    if (x == "in")     return {TokenType::IN, x};
    if (x == "while")  return {TokenType::WHILE, x};
    if (x == "return") return {TokenType::RETURN, x};
    if (x == "print")  return {TokenType::PRINT, x};
    if (x == "break")  return {TokenType::BREAK, x};
    if (x == "continue") return {TokenType::CONTINUE, x};

    if (x == "i32")    return {TokenType::I32, x};
    if (x == "bool")   return {TokenType::BOOL, x};
    if (x == "true")   return {TokenType::TRUE, x};
    if (x == "false")  return {TokenType::FALSE, x};

    // operators

    if (x == "<<=") return {TokenType::SHIFT_LEFT_ASSIGN, x};
    if (x == ">>=") return {TokenType::SHIFT_RIGHT_ASSIGN, x};
    if (x == "++") return {TokenType::INCREMENT, x};
    if (x == "--") return {TokenType::DECREMENT, x};
    if (x == "+=") return {TokenType::PLUS_ASSIGN, x};
    if (x == "-=") return {TokenType::MINUS_ASSIGN, x};
    if (x == "*=") return {TokenType::STAR_ASSIGN, x};
    if (x == "/=") return {TokenType::SLASH_ASSIGN, x};
    if (x == "%=") return {TokenType::MOD_ASSIGN, x};
    if (x == "&=") return {TokenType::BIT_AND_ASSIGN, x};
    if (x == "|=") return {TokenType::BIT_OR_ASSIGN, x};
    if (x == "^=") return {TokenType::BIT_XOR_ASSIGN, x};

    if (x == "->") return {TokenType::ARROW, x};
    if (x == "<<") return {TokenType::SHIFT_LEFT, x};
    if (x == ">>") return {TokenType::SHIFT_RIGHT, x};

    if (x == "==") return {TokenType::EQ, x};
    if (x == "!=") return {TokenType::NEQ, x};
    if (x == "<=") return {TokenType::LE, x};
    if (x == ">=") return {TokenType::GE, x};
    if (x == ".") return {TokenType::DOT, x};
    if (x == "..") return {TokenType::RANGE, x};

    if (x == "<")  return {TokenType::LT, x};
    if (x == ">")  return {TokenType::GT, x};

    if (x == "&") return {TokenType::BIT_AND, x};
    if (x == "|") return {TokenType::BIT_OR, x};
    if (x == "^") return {TokenType::BIT_XOR, x};
    if (x == "&&") return {TokenType::AND, x};
    if (x == "||") return {TokenType::OR, x};

    if (x == "=")  return {TokenType::ASSIGN, x};
    if (x == "+")  return {TokenType::PLUS, x};
    if (x == "-")  return {TokenType::MINUS, x};
    if (x == "*")  return {TokenType::STAR, x};
    if (x == "/")  return {TokenType::SLASH, x};
    if (x == "%")  return {TokenType::MOD, x};
    if (x == "!")  return {TokenType::NOT, x};


    // punctuation

    if (x == "(") return {TokenType::LPAREN, x};
    if (x == ")") return {TokenType::RPAREN, x};
    if (x == "[") return {TokenType::LBRACKET, x};
    if (x == "]") return {TokenType::RBRACKET, x};
    if (x == "{") return {TokenType::LBRACE, x};
    if (x == "}") return {TokenType::RBRACE, x};

    if (x == ",") return {TokenType::COMMA, x};
    if (x == ":") return {TokenType::COLON, x};
    if (x == ";") return {TokenType::SEMICOLON, x};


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

        if (Program[i] == '/' && i + 1 < Program.size() && Program[i + 1] == '/') {
            while (i < Program.size() && Program[i] != '\n') ++i;
            continue;
        }

        if (isalpha(ch) || Program[i] == '_') {
            const size_t start = i++;
            while (i < Program.size()) {
                const unsigned char next = static_cast<unsigned char>(Program[i]);
                if (!isalnum(next) && Program[i] != '_') break;
                ++i;
            }
            const string text = Program.substr(start, i - start);
            Token token = match(text);
            if (token.type == TokenType::MISMATCH) {
                token = {TokenType::IDENTIFIER, text};
            }
            tokens.push_back(std::move(token));
            continue;
        }

        if (isdigit(ch)) {
            const size_t start = i++;
            while (i < Program.size() &&
                   isdigit(static_cast<unsigned char>(Program[i]))) {
                ++i;
            }
            if (i < Program.size()) {
                const unsigned char next = static_cast<unsigned char>(Program[i]);
                if (isalpha(next) || Program[i] == '_') {
                    throw pair<size_t, char>{i, Program[i]};
                }
            }
            tokens.push_back({TokenType::NUMBER, Program.substr(start, i - start)});
            continue;
        }

        Token token = {TokenType::MISMATCH, ""};
        if (i + 2 < Program.size()) {
            token = match(Program.substr(i, 3));
        }
        if (token.type != TokenType::MISMATCH) {
            tokens.push_back(std::move(token));
            i += 3;
            continue;
        }
        if (i + 1 < Program.size()) {
            token = match(Program.substr(i, 2));
        }
        if (token.type != TokenType::MISMATCH) {
            tokens.push_back(std::move(token));
            i += 2;
            continue;
        }

        token = match(Program.substr(i, 1));
        if (token.type == TokenType::MISMATCH) {
            throw pair<size_t, char>{i, Program[i]};
        }
        tokens.push_back(std::move(token));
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
        case TokenType::FOR:        return "FOR";
        case TokenType::IN:         return "IN";
        case TokenType::WHILE:      return "WHILE";
        case TokenType::RETURN:     return "RETURN";
        case TokenType::PRINT:      return "PRINT";
        case TokenType::BREAK:      return "BREAK";
        case TokenType::CONTINUE:   return "CONTINUE";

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
        case TokenType::RANGE:      return "RANGE";
        case TokenType::LT:         return "LT";
        case TokenType::GT:         return "GT";
        case TokenType::AND:        return "AND";
        case TokenType::OR:         return "OR";
        case TokenType::BIT_AND:    return "BIT_AND";
        case TokenType::BIT_OR:     return "BIT_OR";
        case TokenType::BIT_XOR:    return "BIT_XOR";
        case TokenType::SHIFT_LEFT: return "SHIFT_LEFT";
        case TokenType::SHIFT_RIGHT:return "SHIFT_RIGHT";
        case TokenType::INCREMENT:  return "INCREMENT";
        case TokenType::DECREMENT:  return "DECREMENT";
        case TokenType::PLUS_ASSIGN:return "PLUS_ASSIGN";
        case TokenType::MINUS_ASSIGN:return "MINUS_ASSIGN";
        case TokenType::STAR_ASSIGN:return "STAR_ASSIGN";
        case TokenType::SLASH_ASSIGN:return "SLASH_ASSIGN";
        case TokenType::MOD_ASSIGN: return "MOD_ASSIGN";
        case TokenType::BIT_AND_ASSIGN: return "BIT_AND_ASSIGN";
        case TokenType::BIT_OR_ASSIGN: return "BIT_OR_ASSIGN";
        case TokenType::BIT_XOR_ASSIGN: return "BIT_XOR_ASSIGN";
        case TokenType::SHIFT_LEFT_ASSIGN: return "SHIFT_LEFT_ASSIGN";
        case TokenType::SHIFT_RIGHT_ASSIGN: return "SHIFT_RIGHT_ASSIGN";

        case TokenType::ASSIGN:     return "ASSIGN";
        case TokenType::PLUS:       return "PLUS";
        case TokenType::MINUS:      return "MINUS";
        case TokenType::STAR:       return "STAR";
        case TokenType::SLASH:      return "SLASH";
        case TokenType::MOD:        return "MOD";
        case TokenType::NOT:        return "NOT";

        case TokenType::LPAREN:     return "LPAREN";
        case TokenType::RPAREN:     return "RPAREN";
        case TokenType::LBRACKET:   return "LBRACKET";
        case TokenType::RBRACKET:   return "RBRACKET";
        case TokenType::LBRACE:     return "LBRACE";
        case TokenType::RBRACE:     return "RBRACE";
        case TokenType::COMMA:      return "COMMA";
        case TokenType::COLON:      return "COLON";
        case TokenType::SEMICOLON:  return "SEMI";

        // // SKIP
        // case TokenType::WHITESPACE: return "WHITESPACE"; 
        // case TokenType::COMMENT:    return "COMMENT";
        
        case TokenType::END:        return "EOF";
        case TokenType::MISMATCH:   return "MISMATCH";
        case TokenType::DOT:        return "DOT";
    }

    return "UNKNOWN";
}

int main(int argc, char* argv[]) {
    if (argc != 4) {
        cerr << "Usage: " << argv[0]
             << " <input.mrs> <log.log> <tokens.txt>\n";
        return 1;
    }

    ifstream fin(argv[1], ios::binary);
    if (!fin) {
        cerr << "[Lexer] cannot open input file: " << argv[1] << '\n';
        return 1;
    }
    ofstream logf(argv[2]);
    if (!logf) {
        cerr << "[Lexer] cannot open log file: " << argv[2] << '\n';
        return 1;
    }

    string Program;
    stringstream ss;
    ss << fin.rdbuf();
    Program = ss.str();
    if (fin.bad()) {
        cerr << "[Lexer] failed while reading input: " << argv[1] << '\n';
        return 1;
    }

    vector<Token> tokens;
    try {
        tokens = lex(Program);
    }
    catch (const pair<size_t, char>& e) {
        string msg = "ERROR at " + to_string(e.first) + ": ERROR_CHAR('" + e.second + "')\n";
        cerr << "[Lexer] " << msg;
        logf << msg;
        return 1;
    }

    ofstream fout(argv[3], ios::trunc);
    if (!fout) {
        const string message = "[Lexer] cannot open token output: " + string(argv[3]) + '\n';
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
        const string message = "[Lexer] failed while writing token output: " + string(argv[3]) + '\n';
        cerr << message;
        logf << message;
        return 1;
    }
    return 0;
}