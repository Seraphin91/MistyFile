#pragma once

// Petit lecteur / écrivain JSON (réponses de Google, liste des jeux sur le Drive).
// Prudent avec ce qui vient du réseau : profondeur et taille limitées, UTF-8 vérifié pour les
// \u, aucune exception. Les objets gardent l'ordre de leurs clés (fichiers lisibles).

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace sb::json {

class Value {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Value() = default;
    Value(bool b) : type_(Type::Bool), bool_(b) {}
    Value(int n) : type_(Type::Number), number_(n) {}
    Value(long long n) : type_(Type::Number), number_(static_cast<double>(n)) {}
    Value(unsigned long long n) : type_(Type::Number), number_(static_cast<double>(n)) {}
    Value(double n) : type_(Type::Number), number_(n) {}
    Value(const char* s) : type_(Type::String), string_(s ? s : "") {}
    Value(std::string s) : type_(Type::String), string_(std::move(s)) {}
    static Value array() { Value v; v.type_ = Type::Array; return v; }
    static Value object() { Value v; v.type_ = Type::Object; return v; }

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::Null; }
    bool isObject() const { return type_ == Type::Object; }
    bool isArray() const { return type_ == Type::Array; }
    bool isString() const { return type_ == Type::String; }

    // Lecture tolérante : valeur absente ou d'un autre type -> valeur de repli.
    const Value& operator[](const std::string& key) const;  // membre d'un objet (Null si absent)
    const Value& operator[](size_t index) const;           // élément d'un tableau (Null si absent)
    bool has(const std::string& key) const;
    std::string str(const std::string& fallback = "") const;
    double number(double fallback = 0.0) const;
    // Nombre entier : un nombre, ou un texte de chiffres (Google écrit les tailles en texte).
    long long integer(long long fallback = 0) const;
    bool boolean(bool fallback = false) const;
    const std::vector<Value>& items() const { return array_; }
    const std::vector<std::pair<std::string, Value>>& members() const { return object_; }

    // Construction
    Value& set(const std::string& key, Value value);  // remplace la clé si elle existe
    void push(Value value);

    std::string dump(bool pretty = false) const;

private:
    void dumpTo(std::string& out, bool pretty, int indent) const;

    Type type_ = Type::Null;
    bool bool_ = false;
    double number_ = 0.0;
    std::string string_;
    std::vector<Value> array_;
    std::vector<std::pair<std::string, Value>> object_;
};

// Texte JSON -> valeur. err explique l'erreur (position comprise).
bool parse(const std::string& text, Value& out, std::string& err);

// Texte entre guillemets, caractères spéciaux échappés.
std::string quote(const std::string& text);

}  // namespace sb::json
