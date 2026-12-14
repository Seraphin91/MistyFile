#pragma once

// Traductions (PC et Switch).
//
// Les textes du code sont écrits en anglais : c'est la langue par défaut (première
// installation) et celle de secours quand une traduction manque. Chaque autre langue est une
// table « texte anglais -> traduction » dans core/lang/<code>.inc.
//
// Ajouter une langue : copier lang/fr.inc en lang/<code>.inc, traduire la 2e colonne, puis
// l'ajouter à kLanguages dans i18n.cpp (code, nom dans la langue elle-même, règle du pluriel).
// Le selftest vérifie que chaque texte du code a sa traduction dans chaque table.
//
// Dans le code :
//   tr("Settings")                          texte fixe
//   trf("Remove \"{0}\"?", name)            {0}, {1}... remplacés par les arguments
//   trn("{0} game", "{0} games", n)         singulier / pluriel selon la langue, {0} = n
// Les textes passés à tr / trf / trn doivent être des littéraux (le selftest les relève).
//
// Les textes parlent de « la Switch ». Pour une autre console, son nom y est mis à la place au
// moment de l'affichage (« la 3DS ») : un seul texte à écrire et à traduire. L'app PC choisit le
// nom par fil d'exécution (ConsoleScope) : ses parties Switch et 3DS travaillent en même temps.

#include <cstddef>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace sb::i18n {

struct Language {
    const char* code;  // "en", "fr"...
    const char* name;  // dans la langue elle-même : "English", "Français"
};

size_t languageCount();
const Language& languageAt(size_t index);
int languageIndex(std::string_view code);  // -1 : inconnue
// Langue inconnue (fichier d'une version plus récente...) : anglais.
void setLanguage(std::string_view code);
const char* language();  // code de la langue en cours
std::string normalize(std::string_view code);  // code connu, sinon "en"
char decimalSeparator();  // "." en anglais, "," en français

// Nom de la console pour toute l'app (app 3DS) : nom littéral.
void setConsoleName(const char* name);
const char* consoleName();  // nom en cours : "Switch", "3DS"
// Nom de la console pour ce fil d'exécution, jusqu'à la fin du bloc (nullptr : celui de l'app).
class ConsoleScope {
public:
    explicit ConsoleScope(const char* name);
    ~ConsoleScope();
    ConsoleScope(const ConsoleScope&) = delete;
    ConsoleScope& operator=(const ConsoleScope&) = delete;

private:
    const char* previous_;
};

const char* translate(const char* text);
std::string format(const char* pattern, const std::string* args, size_t count);
const char* pluralForm(const char* one, const char* other, long long n);

// Date enregistrée "jj/mm/aaaa hh:mm" -> format de la langue (anglais : "aaaa-mm-jj hh:mm").
std::string date(const std::string& stored);

// Pour le selftest : la langue a-t-elle une traduction de ce texte ?
bool hasTranslation(std::string_view code, std::string_view text);
std::vector<std::string_view> keys(std::string_view code);  // textes anglais de la table

namespace detail {
inline std::string arg(const std::string& s) { return s; }
inline std::string arg(std::string_view s) { return std::string(s); }
inline std::string arg(const char* s) { return s ? s : ""; }
template <class T, std::enable_if_t<std::is_integral_v<T>, int> = 0>
std::string arg(T v) {
    return std::to_string(v);
}
}  // namespace detail

}  // namespace sb::i18n

namespace sb {

// Marque un texte à traduire plus tard (rangé dans une table...), traduit à l'affichage avec tr(variable).
constexpr const char* N_(const char* text) { return text; }

inline const char* tr(const char* text) { return i18n::translate(text); }

template <class... A>
std::string trf(const char* text, const A&... args) {
    const std::string list[] = {i18n::detail::arg(args)..., std::string()};
    return i18n::format(i18n::translate(text), list, sizeof...(A));
}

template <class N>
std::string trn(const char* one, const char* other, N n) {
    const std::string list[] = {i18n::detail::arg(n)};
    return i18n::format(i18n::pluralForm(one, other, static_cast<long long>(n)), list, 1);
}

}  // namespace sb
