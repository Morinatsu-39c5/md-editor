/*
 * texmath.c — LaTeX math to MathML, in plain C.
 *
 * Covers what Markdown documents use in practice: scripts and primes,
 * fractions / binomials / roots, Greek letters and ~300 symbols, large
 * operators with limits, function names, \left…\middle…\right and \big…,
 * accents and over/under braces, font styles (\mathbb, \mathcal, \mathbf, …,
 * mapped to Unicode math alphanumerics), \text, spacing, colour, \boxed,
 * \not, \overset/\underset, \xrightarrow, and the matrix / cases / aligned /
 * gathered / array environments. Rendering is left to the browser's MathML
 * engine (WebKit + STIX Two Math on macOS).
 */
#include "texmath.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { V_NONE, V_NORMAL, V_BOLD, V_ITALIC, V_BOLDITALIC, V_SCRIPT, V_FRAKTUR, V_DOUBLE, V_SANS, V_MONO };

enum {
    K_ORD,       /* ordinary: scripts attach as sub/superscripts */
    K_LARGEOP,   /* \sum …: limits above/below in display style */
    K_INTEGRAL,  /* \int …: scripts at the side unless \limits */
    K_LIMITFN,   /* \lim, \max …: limits below in display style */
    K_OVERBRACE, /* ^ goes above */
    K_UNDERBRACE /* _ goes below */
};

typedef struct {
    const char *s;
    size_t n, i;
    int depth;
    int variant;
} TP;

typedef struct {
    Buf b;
    int kind;
    int limits; /* -1 default, 0 \nolimits, 1 \limits */
    int fn;     /* function name such as \sin or \lim */
} Atom;

static void parse_list(TP *p, Buf *o, int in_opt);
static void parse_atom(TP *p, Atom *a);
static void parse_scripts(TP *p, Atom *a);
static void read_arg(TP *p, Buf *o);

/* ------------------------------------------------------------------ */
/* output helpers                                                     */
/* ------------------------------------------------------------------ */

static void esc(Buf *o, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        switch (s[i]) {
        case '&': buf_puts(o, "&amp;"); break;
        case '<': buf_puts(o, "&lt;"); break;
        case '>': buf_puts(o, "&gt;"); break;
        case '"': buf_puts(o, "&quot;"); break;
        default: buf_putc(o, s[i]);
        }
    }
}

static void put_utf8(Buf *o, unsigned cp) {
    char b[4];
    if (cp < 0x80) { buf_putc(o, (char)cp); return; }
    if (cp < 0x800) {
        b[0] = (char)(0xC0 | (cp >> 6));
        b[1] = (char)(0x80 | (cp & 0x3F));
        buf_put(o, b, 2);
    } else if (cp < 0x10000) {
        b[0] = (char)(0xE0 | (cp >> 12));
        b[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        b[2] = (char)(0x80 | (cp & 0x3F));
        buf_put(o, b, 3);
    } else {
        b[0] = (char)(0xF0 | (cp >> 18));
        b[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        b[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        b[3] = (char)(0x80 | (cp & 0x3F));
        buf_put(o, b, 4);
    }
}

static void wrap(Buf *o, const char *open, Buf *in, const char *close) {
    buf_puts(o, open);
    if (in->len) buf_put(o, in->data, in->len);
    buf_puts(o, close);
}

/* Unicode mathematical alphanumerics for \mathbb, \mathcal, … */
static unsigned styled(int v, unsigned c) {
    int up = c >= 'A' && c <= 'Z', lo = c >= 'a' && c <= 'z', dg = c >= '0' && c <= '9';
    if (!up && !lo && !dg) return c;
    switch (v) {
    case V_BOLD:
        return up ? 0x1D400 + c - 'A' : lo ? 0x1D41A + c - 'a' : 0x1D7CE + c - '0';
    case V_ITALIC:
        if (c == 'h') return 0x210E;
        return up ? 0x1D434 + c - 'A' : lo ? 0x1D44E + c - 'a' : c;
    case V_BOLDITALIC:
        return up ? 0x1D468 + c - 'A' : lo ? 0x1D482 + c - 'a' : 0x1D7CE + c - '0';
    case V_SCRIPT: {
        static const char ex[] = "BEFHILMRego";
        static const unsigned exv[] = {0x212C, 0x2130, 0x2131, 0x210B, 0x2110, 0x2112, 0x2133, 0x211B, 0x212F, 0x210A, 0x2134};
        const char *e = strchr(ex, (int)c);
        if (e && !dg) return exv[e - ex];
        return up ? 0x1D49C + c - 'A' : lo ? 0x1D4B6 + c - 'a' : c;
    }
    case V_FRAKTUR: {
        static const char ex[] = "CHIRZ";
        static const unsigned exv[] = {0x212D, 0x210C, 0x2111, 0x211C, 0x2128};
        const char *e = strchr(ex, (int)c);
        if (e && !dg) return exv[e - ex];
        return up ? 0x1D504 + c - 'A' : lo ? 0x1D51E + c - 'a' : c;
    }
    case V_DOUBLE: {
        static const char ex[] = "CHNPQRZ";
        static const unsigned exv[] = {0x2102, 0x210D, 0x2115, 0x2119, 0x211A, 0x211D, 0x2124};
        const char *e = strchr(ex, (int)c);
        if (e && !dg) return exv[e - ex];
        return up ? 0x1D538 + c - 'A' : lo ? 0x1D552 + c - 'a' : 0x1D7D8 + c - '0';
    }
    case V_SANS:
        return up ? 0x1D5A0 + c - 'A' : lo ? 0x1D5BA + c - 'a' : 0x1D7E2 + c - '0';
    case V_MONO:
        return up ? 0x1D670 + c - 'A' : lo ? 0x1D68A + c - 'a' : 0x1D7F6 + c - '0';
    }
    return c;
}

static void emit_mi_char(TP *p, Buf *o, unsigned c) {
    if (p->variant == V_NORMAL) buf_puts(o, "<mi mathvariant=\"normal\">");
    else buf_puts(o, "<mi>");
    unsigned s = styled(p->variant, c);
    if (s == c) esc(o, (const char *)&(char){(char)c}, 1);
    else put_utf8(o, s);
    buf_puts(o, "</mi>");
}

static void emit_mo(Buf *o, const char *ch, const char *attrs) {
    buf_puts(o, "<mo");
    if (attrs) {
        buf_putc(o, ' ');
        buf_puts(o, attrs);
    }
    buf_putc(o, '>');
    esc(o, ch, strlen(ch));
    buf_puts(o, "</mo>");
}

static void emit_space(Buf *o, const char *w) { buf_printf(o, "<mspace width=\"%s\"></mspace>", w); }

static void emit_error(Buf *o, const char *s, size_t n) {
    buf_puts(o, "<merror><mtext>");
    esc(o, s, n);
    buf_puts(o, "</mtext></merror>");
}

/* ------------------------------------------------------------------ */
/* symbols                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *name, *ch;
    char type; /* i: identifier, I: upright identifier, o: operator, L: large op, N: integral,
                  f: function name, l: function with limits, O/C: opening / closing fence */
} Sym;

static const Sym SYMS[] = {
    /* Greek */
    {"alpha", "α", 'i'}, {"beta", "β", 'i'}, {"gamma", "γ", 'i'}, {"delta", "δ", 'i'}, {"epsilon", "ϵ", 'i'},
    {"varepsilon", "ε", 'i'}, {"zeta", "ζ", 'i'}, {"eta", "η", 'i'}, {"theta", "θ", 'i'}, {"vartheta", "ϑ", 'i'},
    {"iota", "ι", 'i'}, {"kappa", "κ", 'i'}, {"varkappa", "ϰ", 'i'}, {"lambda", "λ", 'i'}, {"mu", "μ", 'i'},
    {"nu", "ν", 'i'}, {"xi", "ξ", 'i'}, {"omicron", "ο", 'i'}, {"pi", "π", 'i'}, {"varpi", "ϖ", 'i'},
    {"rho", "ρ", 'i'}, {"varrho", "ϱ", 'i'}, {"sigma", "σ", 'i'}, {"varsigma", "ς", 'i'}, {"tau", "τ", 'i'},
    {"upsilon", "υ", 'i'}, {"phi", "ϕ", 'i'}, {"varphi", "φ", 'i'}, {"chi", "χ", 'i'}, {"psi", "ψ", 'i'},
    {"omega", "ω", 'i'}, {"digamma", "ϝ", 'i'},
    {"Gamma", "Γ", 'I'}, {"Delta", "Δ", 'I'}, {"Theta", "Θ", 'I'}, {"Lambda", "Λ", 'I'}, {"Xi", "Ξ", 'I'},
    {"Pi", "Π", 'I'}, {"Sigma", "Σ", 'I'}, {"Upsilon", "Υ", 'I'}, {"Phi", "Φ", 'I'}, {"Psi", "Ψ", 'I'},
    {"Omega", "Ω", 'I'}, {"varGamma", "𝛤", 'i'}, {"varDelta", "𝛥", 'i'}, {"varTheta", "𝛩", 'i'},
    {"varLambda", "𝛬", 'i'}, {"varPi", "𝛱", 'i'}, {"varSigma", "𝛴", 'i'}, {"varPhi", "𝛷", 'i'},
    {"varPsi", "𝛹", 'i'}, {"varOmega", "𝛺", 'i'},
    /* letter-like */
    {"infty", "∞", 'I'}, {"partial", "∂", 'I'}, {"nabla", "∇", 'I'}, {"emptyset", "∅", 'I'},
    {"varnothing", "∅", 'I'}, {"hbar", "ℏ", 'I'}, {"hslash", "ℏ", 'I'}, {"ell", "ℓ", 'I'}, {"Re", "ℜ", 'I'},
    {"Im", "ℑ", 'I'}, {"aleph", "ℵ", 'I'}, {"beth", "ℶ", 'I'}, {"gimel", "ℷ", 'I'}, {"wp", "℘", 'I'},
    {"top", "⊤", 'I'}, {"bot", "⊥", 'I'}, {"angle", "∠", 'I'}, {"measuredangle", "∡", 'I'},
    {"triangle", "△", 'I'}, {"square", "□", 'I'}, {"Box", "□", 'I'}, {"blacksquare", "■", 'I'},
    {"Diamond", "◊", 'I'}, {"lozenge", "◊", 'I'}, {"clubsuit", "♣", 'I'}, {"diamondsuit", "♢", 'I'},
    {"heartsuit", "♡", 'I'}, {"spadesuit", "♠", 'I'}, {"flat", "♭", 'I'}, {"natural", "♮", 'I'},
    {"sharp", "♯", 'I'}, {"prime", "′", 'o'}, {"backprime", "‵", 'o'}, {"imath", "ı", 'i'}, {"jmath", "ȷ", 'i'},
    {"complement", "∁", 'I'}, {"eth", "ð", 'i'}, {"mho", "℧", 'I'}, {"checkmark", "✓", 'I'},
    {"dagger", "†", 'o'}, {"ddagger", "‡", 'o'}, {"S", "§", 'I'}, {"P", "¶", 'I'}, {"copyright", "©", 'I'},
    {"pounds", "£", 'I'}, {"degree", "°", 'I'}, {"circledR", "®", 'I'}, {"backslash", "\\", 'o'},
    {"forall", "∀", 'o'}, {"exists", "∃", 'o'}, {"nexists", "∄", 'o'}, {"neg", "¬", 'o'}, {"lnot", "¬", 'o'},
    /* binary operators */
    {"pm", "±", 'o'}, {"mp", "∓", 'o'}, {"times", "×", 'o'}, {"div", "÷", 'o'}, {"cdot", "⋅", 'o'},
    {"ast", "∗", 'o'}, {"star", "⋆", 'o'}, {"circ", "∘", 'o'}, {"bullet", "∙", 'o'}, {"oplus", "⊕", 'o'},
    {"ominus", "⊖", 'o'}, {"otimes", "⊗", 'o'}, {"oslash", "⊘", 'o'}, {"odot", "⊙", 'o'}, {"cup", "∪", 'o'},
    {"cap", "∩", 'o'}, {"sqcup", "⊔", 'o'}, {"sqcap", "⊓", 'o'}, {"uplus", "⊎", 'o'}, {"vee", "∨", 'o'},
    {"lor", "∨", 'o'}, {"wedge", "∧", 'o'}, {"land", "∧", 'o'}, {"setminus", "∖", 'o'},
    {"smallsetminus", "∖", 'o'}, {"wr", "≀", 'o'}, {"amalg", "⨿", 'o'}, {"bigcirc", "◯", 'o'},
    {"triangleleft", "◁", 'o'}, {"triangleright", "▷", 'o'}, {"lhd", "⊲", 'o'}, {"rhd", "⊳", 'o'},
    {"unlhd", "⊴", 'o'}, {"unrhd", "⊵", 'o'}, {"cdotp", "·", 'o'}, {"centerdot", "⋅", 'o'},
    {"ltimes", "⋉", 'o'}, {"rtimes", "⋊", 'o'}, {"boxplus", "⊞", 'o'}, {"boxminus", "⊟", 'o'},
    {"boxtimes", "⊠", 'o'}, {"boxdot", "⊡", 'o'}, {"divideontimes", "⋇", 'o'}, {"dotplus", "∔", 'o'},
    {"intercal", "⊺", 'o'}, {"barwedge", "⊼", 'o'}, {"veebar", "⊻", 'o'},
    /* relations */
    {"leq", "≤", 'o'}, {"le", "≤", 'o'}, {"geq", "≥", 'o'}, {"ge", "≥", 'o'}, {"neq", "≠", 'o'}, {"ne", "≠", 'o'},
    {"equiv", "≡", 'o'}, {"approx", "≈", 'o'}, {"approxeq", "≊", 'o'}, {"sim", "∼", 'o'}, {"simeq", "≃", 'o'},
    {"cong", "≅", 'o'}, {"propto", "∝", 'o'}, {"varpropto", "∝", 'o'}, {"ll", "≪", 'o'}, {"gg", "≫", 'o'},
    {"lll", "⋘", 'o'}, {"ggg", "⋙", 'o'}, {"leqslant", "⩽", 'o'}, {"geqslant", "⩾", 'o'}, {"leqq", "≦", 'o'},
    {"geqq", "≧", 'o'}, {"lesssim", "≲", 'o'}, {"gtrsim", "≳", 'o'}, {"lessgtr", "≶", 'o'}, {"gtrless", "≷", 'o'},
    {"prec", "≺", 'o'}, {"succ", "≻", 'o'}, {"preceq", "⪯", 'o'}, {"succeq", "⪰", 'o'}, {"subset", "⊂", 'o'},
    {"supset", "⊃", 'o'}, {"subseteq", "⊆", 'o'}, {"supseteq", "⊇", 'o'}, {"subsetneq", "⊊", 'o'},
    {"supsetneq", "⊋", 'o'}, {"nsubseteq", "⊈", 'o'}, {"nsupseteq", "⊉", 'o'}, {"in", "∈", 'o'},
    {"notin", "∉", 'o'}, {"ni", "∋", 'o'}, {"owns", "∋", 'o'}, {"mid", "∣", 'o'}, {"nmid", "∤", 'o'},
    {"parallel", "∥", 'o'}, {"nparallel", "∦", 'o'}, {"perp", "⊥", 'o'}, {"vdash", "⊢", 'o'},
    {"dashv", "⊣", 'o'}, {"models", "⊨", 'o'}, {"vDash", "⊨", 'o'}, {"Vdash", "⊩", 'o'}, {"doteq", "≐", 'o'},
    {"triangleq", "≜", 'o'}, {"asymp", "≍", 'o'}, {"bowtie", "⋈", 'o'}, {"Join", "⋈", 'o'}, {"smile", "⌣", 'o'},
    {"frown", "⌢", 'o'}, {"coloneqq", "≔", 'o'}, {"eqqcolon", "≕", 'o'}, {"therefore", "∴", 'o'},
    {"because", "∵", 'o'}, {"nless", "≮", 'o'}, {"ngtr", "≯", 'o'}, {"nleq", "≰", 'o'}, {"ngeq", "≱", 'o'},
    {"nsim", "≁", 'o'}, {"ncong", "≇", 'o'}, {"sqsubset", "⊏", 'o'}, {"sqsupset", "⊐", 'o'},
    {"sqsubseteq", "⊑", 'o'}, {"sqsupseteq", "⊒", 'o'}, {"between", "≬", 'o'}, {"pitchfork", "⋔", 'o'},
    {"circeq", "≗", 'o'}, {"bumpeq", "≏", 'o'}, {"Bumpeq", "≎", 'o'}, {"eqcirc", "≖", 'o'},
    /* arrows */
    {"to", "→", 'o'}, {"rightarrow", "→", 'o'}, {"leftarrow", "←", 'o'}, {"gets", "←", 'o'},
    {"leftrightarrow", "↔", 'o'}, {"Rightarrow", "⇒", 'o'}, {"Leftarrow", "⇐", 'o'}, {"Leftrightarrow", "⇔", 'o'},
    {"implies", "⟹", 'o'}, {"impliedby", "⟸", 'o'}, {"iff", "⟺", 'o'}, {"longrightarrow", "⟶", 'o'},
    {"longleftarrow", "⟵", 'o'}, {"longleftrightarrow", "⟷", 'o'}, {"Longrightarrow", "⟹", 'o'},
    {"Longleftarrow", "⟸", 'o'}, {"Longleftrightarrow", "⟺", 'o'}, {"mapsto", "↦", 'o'},
    {"longmapsto", "⟼", 'o'}, {"uparrow", "↑", 'o'}, {"downarrow", "↓", 'o'}, {"updownarrow", "↕", 'o'},
    {"Uparrow", "⇑", 'o'}, {"Downarrow", "⇓", 'o'}, {"Updownarrow", "⇕", 'o'}, {"nearrow", "↗", 'o'},
    {"searrow", "↘", 'o'}, {"swarrow", "↙", 'o'}, {"nwarrow", "↖", 'o'}, {"hookrightarrow", "↪", 'o'},
    {"hookleftarrow", "↩", 'o'}, {"rightharpoonup", "⇀", 'o'}, {"rightharpoondown", "⇁", 'o'},
    {"leftharpoonup", "↼", 'o'}, {"leftharpoondown", "↽", 'o'}, {"rightleftharpoons", "⇌", 'o'},
    {"leftrightharpoons", "⇋", 'o'}, {"leadsto", "⇝", 'o'}, {"rightrightarrows", "⇉", 'o'},
    {"leftleftarrows", "⇇", 'o'}, {"twoheadrightarrow", "↠", 'o'}, {"twoheadleftarrow", "↞", 'o'},
    {"nrightarrow", "↛", 'o'}, {"nleftarrow", "↚", 'o'}, {"nRightarrow", "⇏", 'o'}, {"nLeftarrow", "⇍", 'o'},
    {"nleftrightarrow", "↮", 'o'}, {"nLeftrightarrow", "⇎", 'o'}, {"curvearrowright", "↷", 'o'},
    {"curvearrowleft", "↶", 'o'}, {"circlearrowright", "↻", 'o'}, {"circlearrowleft", "↺", 'o'},
    /* dots & punctuation */
    {"ldots", "…", 'o'}, {"cdots", "⋯", 'o'}, {"vdots", "⋮", 'o'}, {"ddots", "⋱", 'o'}, {"dots", "…", 'o'},
    {"dotsc", "…", 'o'}, {"dotsb", "⋯", 'o'}, {"dotsm", "⋯", 'o'}, {"dotsi", "⋯", 'o'}, {"dotso", "…", 'o'},
    {"colon", ":", 'o'}, {"vert", "|", 'o'}, {"Vert", "‖", 'o'},
    /* fences */
    {"langle", "⟨", 'O'}, {"rangle", "⟩", 'C'}, {"lfloor", "⌊", 'O'}, {"rfloor", "⌋", 'C'},
    {"lceil", "⌈", 'O'}, {"rceil", "⌉", 'C'}, {"lvert", "|", 'O'}, {"rvert", "|", 'C'}, {"lVert", "‖", 'O'},
    {"rVert", "‖", 'C'}, {"lbrace", "{", 'O'}, {"rbrace", "}", 'C'}, {"lbrack", "[", 'O'}, {"rbrack", "]", 'C'},
    {"lgroup", "⟮", 'O'}, {"rgroup", "⟯", 'C'}, {"llbracket", "⟦", 'O'}, {"rrbracket", "⟧", 'C'},
    {"ulcorner", "⌜", 'O'}, {"urcorner", "⌝", 'C'}, {"llcorner", "⌞", 'O'}, {"lrcorner", "⌟", 'C'},
    /* large operators */
    {"sum", "∑", 'L'}, {"prod", "∏", 'L'}, {"coprod", "∐", 'L'}, {"bigcup", "⋃", 'L'}, {"bigcap", "⋂", 'L'},
    {"bigsqcup", "⨆", 'L'}, {"bigvee", "⋁", 'L'}, {"bigwedge", "⋀", 'L'}, {"bigoplus", "⨁", 'L'},
    {"bigotimes", "⨂", 'L'}, {"bigodot", "⨀", 'L'}, {"biguplus", "⨄", 'L'},
    {"int", "∫", 'N'}, {"iint", "∬", 'N'}, {"iiint", "∭", 'N'}, {"iiiint", "⨌", 'N'}, {"oint", "∮", 'N'},
    {"oiint", "∯", 'N'}, {"oiiint", "∰", 'N'}, {"intop", "∫", 'N'}, {"smallint", "∫", 'N'},
    /* function names */
    {"arccos", "arccos", 'f'}, {"arcsin", "arcsin", 'f'}, {"arctan", "arctan", 'f'}, {"arg", "arg", 'f'},
    {"cos", "cos", 'f'}, {"cosh", "cosh", 'f'}, {"cot", "cot", 'f'}, {"coth", "coth", 'f'}, {"csc", "csc", 'f'},
    {"deg", "deg", 'f'}, {"dim", "dim", 'f'}, {"exp", "exp", 'f'}, {"hom", "hom", 'f'}, {"ker", "ker", 'f'},
    {"lg", "lg", 'f'}, {"ln", "ln", 'f'}, {"log", "log", 'f'}, {"sec", "sec", 'f'}, {"sin", "sin", 'f'},
    {"sinh", "sinh", 'f'}, {"tan", "tan", 'f'}, {"tanh", "tanh", 'f'}, {"sgn", "sgn", 'f'}, {"tr", "tr", 'f'},
    {"Tr", "Tr", 'f'}, {"rank", "rank", 'f'}, {"lim", "lim", 'l'}, {"liminf", "lim inf", 'l'},
    {"limsup", "lim sup", 'l'}, {"max", "max", 'l'}, {"min", "min", 'l'}, {"sup", "sup", 'l'},
    {"inf", "inf", 'l'}, {"det", "det", 'l'}, {"gcd", "gcd", 'l'}, {"Pr", "Pr", 'l'}, {"argmax", "arg max", 'l'},
    {"argmin", "arg min", 'l'}, {"injlim", "inj lim", 'l'}, {"projlim", "proj lim", 'l'},
    {NULL, NULL, 0}};

static const Sym *find_sym(const char *name, size_t n) {
    for (const Sym *s = SYMS; s->name; s++)
        if (strlen(s->name) == n && !memcmp(s->name, name, n)) return s;
    return NULL;
}

typedef struct {
    const char *name, *ch;
    int stretchy, under;
} Accent;

static const Accent ACCENTS[] = {
    {"hat", "^", 0, 0},          {"widehat", "^", 1, 0},       {"check", "ˇ", 0, 0},
    {"widecheck", "ˇ", 1, 0},    {"tilde", "~", 0, 0},         {"widetilde", "~", 1, 0},
    {"bar", "¯", 0, 0},          {"overline", "‾", 1, 0},      {"vec", "→", 0, 0},
    {"overrightarrow", "→", 1, 0}, {"overleftarrow", "←", 1, 0}, {"overleftrightarrow", "↔", 1, 0},
    {"dot", "˙", 0, 0},          {"ddot", "¨", 0, 0},          {"dddot", "⃛", 0, 0},
    {"breve", "˘", 0, 0},        {"acute", "´", 0, 0},         {"grave", "`", 0, 0},
    {"mathring", "˚", 0, 0},     {"underline", "_", 1, 1},     {"underrightarrow", "→", 1, 1},
    {"underleftarrow", "←", 1, 1}, {"underleftrightarrow", "↔", 1, 1}, {NULL, NULL, 0, 0}};

/* ------------------------------------------------------------------ */
/* lexing                                                             */
/* ------------------------------------------------------------------ */

static void skip_ws(TP *p) {
    while (p->i < p->n) {
        char c = p->s[p->i];
        if (c == '%') { /* TeX comment */
            while (p->i < p->n && p->s[p->i] != '\n') p->i++;
        } else if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            p->i++;
        } else {
            break;
        }
    }
}

/* Name of the command at p->i ('\' included); returns its length without '\'. */
static size_t peek_cmd(TP *p, const char **name) {
    if (p->i >= p->n || p->s[p->i] != '\\' || p->i + 1 >= p->n) {
        *name = "";
        return 0;
    }
    size_t j = p->i + 1;
    *name = p->s + j;
    if (!isalpha((unsigned char)p->s[j])) return 1;
    while (j < p->n && isalpha((unsigned char)p->s[j])) j++;
    return j - p->i - 1;
}

static int is_cmd(const char *name, size_t n, const char *want) { return strlen(want) == n && !memcmp(name, want, n); }

static size_t take_cmd(TP *p, const char **name) {
    size_t n = peek_cmd(p, name);
    p->i += 1 + n;
    if (n == 0 && p->i > p->n) p->i = p->n;
    return n;
}

/* Raw text of a {group} (no parsing), or a single character. */
static void read_raw(TP *p, Buf *o) {
    skip_ws(p);
    if (p->i >= p->n) return;
    if (p->s[p->i] != '{') {
        buf_putc(o, p->s[p->i++]);
        return;
    }
    int depth = 0;
    size_t start = ++p->i;
    for (; p->i < p->n; p->i++) {
        char c = p->s[p->i];
        if (c == '\\' && p->i + 1 < p->n) { p->i++; continue; }
        if (c == '{') depth++;
        else if (c == '}' && depth-- == 0) break;
    }
    buf_put(o, p->s + start, p->i - start);
    if (p->i < p->n) p->i++;
}

/* [optional argument] parsed as math; returns 0 if absent. */
static int read_opt(TP *p, Buf *o) {
    skip_ws(p);
    if (p->i >= p->n || p->s[p->i] != '[') return 0;
    p->i++;
    parse_list(p, o, 1);
    if (p->i < p->n && p->s[p->i] == ']') p->i++;
    return 1;
}

static void skip_opt_raw(TP *p) {
    skip_ws(p);
    if (p->i < p->n && p->s[p->i] == '[') {
        while (p->i < p->n && p->s[p->i] != ']') p->i++;
        if (p->i < p->n) p->i++;
    }
}

/* A delimiter after \left, \right, \big…: a character or a command. */
static int read_delim(TP *p, Buf *ch) {
    skip_ws(p);
    if (p->i >= p->n) return 0;
    char c = p->s[p->i];
    if (c == '\\') {
        const char *nm;
        size_t n = take_cmd(p, &nm);
        if (n == 1) {
            if (*nm == '{') buf_puts(ch, "{");
            else if (*nm == '}') buf_puts(ch, "}");
            else if (*nm == '|') buf_puts(ch, "‖");
            else buf_putc(ch, *nm);
            return 1;
        }
        const Sym *s = find_sym(nm, n);
        if (s) {
            buf_puts(ch, s->ch);
            return 1;
        }
        return 0;
    }
    p->i++;
    if (c == '.') return 1; /* null delimiter */
    if (c == '<') buf_puts(ch, "⟨");
    else if (c == '>') buf_puts(ch, "⟩");
    else buf_putc(ch, c);
    return 1;
}

/* ------------------------------------------------------------------ */
/* arguments, scripts                                                 */
/* ------------------------------------------------------------------ */

/* One argument: a {group}, a command with its own arguments, or one character. */
static void read_arg(TP *p, Buf *o) {
    skip_ws(p);
    if (p->i >= p->n) {
        buf_puts(o, "<mrow></mrow>");
        return;
    }
    char c = p->s[p->i];
    if (isdigit((unsigned char)c)) { /* \frac12: one digit per argument */
        p->i++;
        buf_puts(o, "<mn>");
        put_utf8(o, styled(p->variant, (unsigned)c));
        buf_puts(o, "</mn>");
        return;
    }
    if (c == '{') {
        p->i++;
        Buf in;
        buf_init(&in);
        parse_list(p, &in, 0);
        if (p->i < p->n && p->s[p->i] == '}') p->i++;
        wrap(o, "<mrow>", &in, "</mrow>");
        buf_free(&in);
        return;
    }
    if (c == '}' || c == '&' || c == '^' || c == '_') {
        buf_puts(o, "<mrow></mrow>");
        return;
    }
    Atom a;
    parse_atom(p, &a);
    if (a.b.len) buf_put(o, a.b.data, a.b.len);
    else buf_puts(o, "<mrow></mrow>");
    buf_free(&a.b);
}

static void parse_scripts(TP *p, Atom *a) {
    Buf sub, sup;
    buf_init(&sub);
    buf_init(&sup);
    int has_sub = 0, has_sup = 0, primes = 0;
    for (;;) {
        skip_ws(p);
        if (p->i >= p->n) break;
        char c = p->s[p->i];
        if (c == '\'' && !has_sup) {
            primes++;
            p->i++;
            continue;
        }
        if (c == '^' && !has_sup) {
            p->i++;
            read_arg(p, &sup);
            has_sup = 1;
            continue;
        }
        if (c == '_' && !has_sub) {
            p->i++;
            read_arg(p, &sub);
            has_sub = 1;
            continue;
        }
        if (c == '\\') {
            const char *nm;
            size_t n = peek_cmd(p, &nm);
            if (is_cmd(nm, n, "limits") || is_cmd(nm, n, "nolimits")) {
                take_cmd(p, &nm);
                a->limits = n == 6;
                continue;
            }
        }
        break;
    }
    if (!has_sub && !has_sup && !primes) {
        buf_free(&sub);
        buf_free(&sup);
        return;
    }
    if (primes) {
        Buf t;
        buf_init(&t);
        buf_puts(&t, "<mrow><mo>");
        buf_puts(&t, primes == 1 ? "′" : primes == 2 ? "″" : "‴");
        buf_puts(&t, "</mo>");
        if (sup.len) buf_put(&t, sup.data, sup.len);
        buf_puts(&t, "</mrow>");
        buf_free(&sup);
        sup = t;
        has_sup = 1;
    }
    Buf base = a->b;
    if (!base.len) buf_puts(&base, "<mrow></mrow>");
    int over = (a->kind == K_LARGEOP || a->kind == K_LIMITFN) ? a->limits != 0 : a->kind == K_INTEGRAL ? a->limits == 1 : 0;
    Buf out;
    buf_init(&out);
    if (a->kind == K_OVERBRACE && has_sup) {
        buf_puts(&out, "<mover>");
        buf_put(&out, base.data, base.len);
        buf_put(&out, sup.data, sup.len);
        buf_puts(&out, "</mover>");
        has_sup = 0;
        buf_free(&base);
        base = out;
        buf_init(&out);
    } else if (a->kind == K_UNDERBRACE && has_sub) {
        buf_puts(&out, "<munder>");
        buf_put(&out, base.data, base.len);
        buf_put(&out, sub.data, sub.len);
        buf_puts(&out, "</munder>");
        has_sub = 0;
        buf_free(&base);
        base = out;
        buf_init(&out);
    }
    if (has_sub || has_sup) {
        const char *tag = over ? (has_sub && has_sup ? "munderover" : has_sub ? "munder" : "mover")
                               : (has_sub && has_sup ? "msubsup" : has_sub ? "msub" : "msup");
        buf_printf(&out, "<%s>", tag);
        buf_put(&out, base.data, base.len);
        if (has_sub) buf_put(&out, sub.data, sub.len);
        if (has_sup) buf_put(&out, sup.data, sup.len);
        buf_printf(&out, "</%s>", tag);
        buf_free(&base);
        a->b = out;
    } else {
        buf_free(&out);
        a->b = base;
    }
    buf_free(&sub);
    buf_free(&sup);
}

/* ------------------------------------------------------------------ */
/* environments                                                       */
/* ------------------------------------------------------------------ */

typedef struct {
    Buf *cells;
    int n, cap;
} Row;

typedef struct {
    Row *rows;
    int n, cap;
} Table;

static void row_add(Row *r, Buf *cell) {
    if (r->n == r->cap) {
        r->cap = r->cap ? r->cap * 2 : 4;
        r->cells = realloc(r->cells, sizeof *r->cells * (size_t)r->cap);
    }
    r->cells[r->n++] = *cell;
}

static Row *table_new_row(Table *t) {
    if (t->n == t->cap) {
        t->cap = t->cap ? t->cap * 2 : 4;
        t->rows = realloc(t->rows, sizeof *t->rows * (size_t)t->cap);
    }
    memset(&t->rows[t->n], 0, sizeof(Row));
    return &t->rows[t->n++];
}

static void table_free(Table *t) {
    for (int r = 0; r < t->n; r++) {
        for (int c = 0; c < t->rows[r].n; c++) buf_free(&t->rows[r].cells[c]);
        free(t->rows[r].cells);
    }
    free(t->rows);
}

/* Cells separated by & and rows by \\, up to \end{…} or the end of input. */
static void parse_table(TP *p, Table *t, int top) {
    Row *row = table_new_row(t);
    for (;;) {
        Buf cell;
        buf_init(&cell);
        parse_list(p, &cell, 0);
        row_add(row, &cell);
        skip_ws(p);
        if (p->i >= p->n) break;
        char c = p->s[p->i];
        if (c == '&') {
            p->i++;
            continue;
        }
        if (c == '}' || c == ']') { /* stray closer */
            p->i++;
            continue;
        }
        if (c == '\\') {
            const char *nm;
            size_t n = peek_cmd(p, &nm);
            if ((n == 1 && *nm == '\\') || is_cmd(nm, n, "cr") || is_cmd(nm, n, "newline")) {
                take_cmd(p, &nm);
                skip_opt_raw(p);
                skip_ws(p);
                const char *nx;
                size_t nn = peek_cmd(p, &nx);
                if (p->i >= p->n || is_cmd(nx, nn, "end")) break; /* trailing \\ */
                row = table_new_row(t);
                continue;
            }
            if (is_cmd(nm, n, "end") && !top) break;
            take_cmd(p, &nm); /* stray \right, \middle or \end */
            if (is_cmd(nm, n, "end")) {
                Buf tmp;
                buf_init(&tmp);
                read_raw(p, &tmp);
                buf_free(&tmp);
                continue;
            }
            if (is_cmd(nm, n, "right") || is_cmd(nm, n, "middle")) {
                Buf tmp;
                buf_init(&tmp);
                read_delim(p, &tmp);
                buf_free(&tmp);
            }
            continue;
        }
        break;
    }
}

/* align: per-column alignment letters, repeating; display: cells in display style;
   pairs: AMS alignment (right/left column pairs). */
static void emit_table(Buf *o, Table *t, const char *align, int display, int pairs) {
    buf_puts(o, "<mtable");
    if (pairs) buf_puts(o, " displaystyle=\"true\"");
    buf_putc(o, '>');
    size_t al = align ? strlen(align) : 0;
    for (int r = 0; r < t->n; r++) {
        buf_puts(o, "<mtr>");
        for (int c = 0; c < t->rows[r].n; c++) {
            char a = al ? align[(size_t)c % al] : 'c';
            const char *ta = a == 'l' ? "left" : a == 'r' ? "right" : "center";
            if (pairs) /* r|l pairs sit flush; consecutive pairs are 2em apart */
                buf_printf(o, "<mtd columnalign=\"%s\" style=\"text-align:%s;padding:0.25em 0 0.25em %s\">", ta, ta,
                           c % 2 == 0 && c ? "2em" : "0");
            else buf_printf(o, "<mtd columnalign=\"%s\" style=\"text-align:%s\">", ta, ta);
            if (display) buf_puts(o, "<mstyle displaystyle=\"true\">");
            buf_puts(o, "<mrow>");
            if (pairs && c % 2) buf_puts(o, "<mi></mi>"); /* keeps "&=" spaced as a relation */
            Buf *cell = &t->rows[r].cells[c];
            if (cell->len) buf_put(o, cell->data, cell->len);
            buf_puts(o, "</mrow>");
            if (display) buf_puts(o, "</mstyle>");
            buf_puts(o, "</mtd>");
        }
        buf_puts(o, "</mtr>");
    }
    buf_puts(o, "</mtable>");
}

static void parse_env(TP *p, Buf *o) {
    Buf name;
    buf_init(&name);
    read_raw(p, &name);
    const char *nm = buf_cstr(&name);
    char spec[64] = "";
    if (!strcmp(nm, "array") || !strcmp(nm, "subarray")) {
        Buf raw;
        buf_init(&raw);
        read_raw(p, &raw);
        size_t k = 0;
        for (const char *c = buf_cstr(&raw); *c && k < sizeof spec - 1; c++)
            if (*c == 'l' || *c == 'c' || *c == 'r') spec[k++] = *c;
        spec[k] = 0;
        buf_free(&raw);
    }
    Table t = {0};
    parse_table(p, &t, 0);
    /* consume \end{…} */
    const char *e;
    size_t en = peek_cmd(p, &e);
    if (is_cmd(e, en, "end")) {
        take_cmd(p, &e);
        Buf tmp;
        buf_init(&tmp);
        read_raw(p, &tmp);
        buf_free(&tmp);
    }
    const char *L = NULL, *R = NULL;
    if (!strcmp(nm, "pmatrix") || !strcmp(nm, "pmatrix*")) L = "(", R = ")";
    else if (!strcmp(nm, "bmatrix") || !strcmp(nm, "bmatrix*")) L = "[", R = "]";
    else if (!strcmp(nm, "Bmatrix")) L = "{", R = "}";
    else if (!strcmp(nm, "vmatrix")) L = "|", R = "|";
    else if (!strcmp(nm, "Vmatrix")) L = "‖", R = "‖";
    else if (!strcmp(nm, "cases") || !strcmp(nm, "dcases")) L = "{";
    else if (!strcmp(nm, "rcases")) R = "}";

    buf_puts(o, "<mrow>");
    if (L) {
        buf_puts(o, "<mo fence=\"true\" stretchy=\"true\" symmetric=\"true\">");
        buf_puts(o, L);
        buf_puts(o, "</mo>");
    }
    if (!strcmp(nm, "aligned") || !strcmp(nm, "align") || !strcmp(nm, "align*") || !strcmp(nm, "split") ||
        !strcmp(nm, "alignat") || !strcmp(nm, "alignat*") || !strcmp(nm, "eqnarray") || !strcmp(nm, "eqnarray*") ||
        !strcmp(nm, "flalign") || !strcmp(nm, "flalign*"))
        emit_table(o, &t, "rl", 1, 1);
    else if (!strcmp(nm, "gathered") || !strcmp(nm, "gather") || !strcmp(nm, "gather*") || !strcmp(nm, "equation") ||
             !strcmp(nm, "equation*") || !strcmp(nm, "multline") || !strcmp(nm, "multline*"))
        emit_table(o, &t, "c", 1, 0);
    else if (!strcmp(nm, "cases") || !strcmp(nm, "rcases"))
        emit_table(o, &t, "l", 0, 0);
    else if (!strcmp(nm, "dcases"))
        emit_table(o, &t, "l", 1, 0);
    else if (!strcmp(nm, "smallmatrix")) {
        buf_puts(o, "<mstyle scriptlevel=\"1\">");
        emit_table(o, &t, "c", 0, 0);
        buf_puts(o, "</mstyle>");
    } else
        emit_table(o, &t, spec[0] ? spec : "c", 0, 0);
    if (R) {
        buf_puts(o, "<mo fence=\"true\" stretchy=\"true\" symmetric=\"true\">");
        buf_puts(o, R);
        buf_puts(o, "</mo>");
    }
    buf_puts(o, "</mrow>");
    table_free(&t);
    buf_free(&name);
}

/* ------------------------------------------------------------------ */
/* commands                                                           */
/* ------------------------------------------------------------------ */

static int font_variant(const char *nm, size_t n) {
    static const struct { const char *name; int v; } F[] = {
        {"mathbb", V_DOUBLE}, {"Bbb", V_DOUBLE},     {"mathbf", V_BOLD},       {"bf", V_BOLD},
        {"mathit", V_ITALIC}, {"mathrm", V_NORMAL},  {"rm", V_NORMAL},         {"mathcal", V_SCRIPT},
        {"mathscr", V_SCRIPT}, {"mathfrak", V_FRAKTUR}, {"frak", V_FRAKTUR},   {"mathsf", V_SANS},
        {"mathtt", V_MONO},   {"boldsymbol", V_BOLDITALIC}, {"bm", V_BOLDITALIC}, {"mathbfit", V_BOLDITALIC},
        {"mathnormal", V_NONE}, {NULL, 0}};
    for (int i = 0; F[i].name; i++)
        if (is_cmd(nm, n, F[i].name)) return F[i].v;
    return -1;
}

static void emit_text(Buf *o, Buf *raw, const char *style) {
    buf_puts(o, "<mtext");
    if (style) buf_printf(o, " style=\"%s\"", style);
    buf_putc(o, '>');
    const char *s = buf_cstr(raw);
    for (size_t i = 0; i < raw->len; i++) {
        if (s[i] == '\\' && i + 1 < raw->len) { /* \{ \% \$ … inside text */
            i++;
            if (!strchr("{}%$&#_ ", s[i])) {
                buf_putc(o, '\\');
                esc(o, s + i, 1);
                continue;
            }
        } else if (s[i] == '~') {
            buf_puts(o, "\xC2\xA0");
            continue;
        } else if (s[i] == '{' || s[i] == '}') {
            continue;
        }
        esc(o, s + i, 1);
    }
    buf_puts(o, "</mtext>");
}

static int valid_color(const char *c) {
    if (!*c || strlen(c) > 32) return 0;
    for (const char *q = c; *q; q++)
        if (!isalnum((unsigned char)*q) && *q != '#') return 0;
    return 1;
}

static void parse_command(TP *p, Atom *a) {
    Buf *o = &a->b;
    const char *nm;
    size_t n = take_cmd(p, &nm);
    if (n == 0) return;
    if (n == 1) {
        switch (*nm) {
        case ',': emit_space(o, "0.1667em"); return;
        case ':': case '>': emit_space(o, "0.2222em"); return;
        case ';': emit_space(o, "0.2778em"); return;
        case '!': emit_space(o, "-0.1667em"); return;
        case ' ': emit_space(o, "0.25em"); return;
        case '{': emit_mo(o, "{", "stretchy=\"false\""); return;
        case '}': emit_mo(o, "}", "stretchy=\"false\""); return;
        case '|': emit_mo(o, "‖", "stretchy=\"false\""); return;
        case '$': case '%': case '#': case '&': case '_':
            buf_puts(o, "<mi mathvariant=\"normal\">");
            esc(o, nm, 1);
            buf_puts(o, "</mi>");
            return;
        default: {
            char ch[2] = {*nm, 0};
            emit_mo(o, ch, NULL);
            return;
        }
        }
    }

    const Sym *s = find_sym(nm, n);
    if (s) {
        switch (s->type) {
        case 'i':
            buf_puts(o, "<mi>");
            buf_puts(o, s->ch);
            buf_puts(o, "</mi>");
            break;
        case 'I':
            buf_puts(o, "<mi mathvariant=\"normal\">");
            buf_puts(o, s->ch);
            buf_puts(o, "</mi>");
            break;
        case 'o': emit_mo(o, s->ch, NULL); break;
        case 'O': emit_mo(o, s->ch, "stretchy=\"false\" form=\"prefix\""); break;
        case 'C': emit_mo(o, s->ch, "stretchy=\"false\" form=\"postfix\""); break;
        case 'L':
            emit_mo(o, s->ch, "largeop=\"true\" movablelimits=\"true\"");
            a->kind = K_LARGEOP;
            break;
        case 'N':
            emit_mo(o, s->ch, "largeop=\"true\"");
            a->kind = K_INTEGRAL;
            break;
        case 'f':
            buf_puts(o, "<mi>");
            buf_puts(o, s->ch);
            buf_puts(o, "</mi><mo>&#x2061;</mo>");
            a->fn = 1;
            break;
        case 'l':
            emit_mo(o, s->ch, "movablelimits=\"true\" form=\"prefix\"");
            a->kind = K_LIMITFN;
            a->fn = 1;
            break;
        }
        return;
    }

    for (const Accent *ac = ACCENTS; ac->name; ac++) {
        if (!is_cmd(nm, n, ac->name)) continue;
        Buf arg;
        buf_init(&arg);
        read_arg(p, &arg);
        buf_puts(o, ac->under ? "<munder accentunder=\"true\">" : "<mover accent=\"true\">");
        buf_put(o, arg.data, arg.len);
        buf_printf(o, "<mo stretchy=\"%s\">", ac->stretchy ? "true" : "false");
        esc(o, ac->ch, strlen(ac->ch));
        buf_puts(o, ac->under ? "</mo></munder>" : "</mo></mover>");
        buf_free(&arg);
        return;
    }

    int v = font_variant(nm, n);
    if (v >= 0) {
        int saved = p->variant;
        p->variant = v;
        read_arg(p, o);
        p->variant = saved;
        return;
    }

    Buf x, y;
    buf_init(&x);
    buf_init(&y);
    if (is_cmd(nm, n, "frac") || is_cmd(nm, n, "dfrac") || is_cmd(nm, n, "tfrac") || is_cmd(nm, n, "cfrac")) {
        read_arg(p, &x);
        read_arg(p, &y);
        int ds = nm[0] == 'd' || nm[0] == 'c', ts = nm[0] == 't';
        if (ds || ts) buf_printf(o, "<mstyle displaystyle=\"%s\">", ds ? "true" : "false");
        buf_puts(o, "<mfrac>");
        buf_put(o, x.data, x.len);
        buf_put(o, y.data, y.len);
        buf_puts(o, "</mfrac>");
        if (ds || ts) buf_puts(o, "</mstyle>");
    } else if (is_cmd(nm, n, "binom") || is_cmd(nm, n, "dbinom") || is_cmd(nm, n, "tbinom") || is_cmd(nm, n, "choose")) {
        read_arg(p, &x);
        read_arg(p, &y);
        int ds = nm[0] == 'd', ts = nm[0] == 't';
        if (ds || ts) buf_printf(o, "<mstyle displaystyle=\"%s\">", ds ? "true" : "false");
        buf_puts(o, "<mrow><mo stretchy=\"true\">(</mo><mfrac linethickness=\"0\">");
        buf_put(o, x.data, x.len);
        buf_put(o, y.data, y.len);
        buf_puts(o, "</mfrac><mo stretchy=\"true\">)</mo></mrow>");
        if (ds || ts) buf_puts(o, "</mstyle>");
    } else if (is_cmd(nm, n, "sqrt")) {
        Buf idx;
        buf_init(&idx);
        int has = read_opt(p, &idx);
        read_arg(p, &x);
        if (has) {
            buf_puts(o, "<mroot>");
            buf_put(o, x.data, x.len);
            buf_puts(o, "<mrow>");
            buf_put(o, idx.data, idx.len);
            buf_puts(o, "</mrow></mroot>");
        } else {
            wrap(o, "<msqrt>", &x, "</msqrt>");
        }
        buf_free(&idx);
    } else if (is_cmd(nm, n, "left")) {
        Buf d;
        buf_init(&d);
        read_delim(p, &d);
        buf_puts(o, "<mrow>");
        if (d.len) {
            buf_puts(o, "<mo fence=\"true\" stretchy=\"true\" symmetric=\"true\" form=\"prefix\">");
            esc(o, d.data, d.len);
            buf_puts(o, "</mo>");
        }
        for (;;) {
            parse_list(p, o, 0);
            const char *c2;
            size_t n2 = peek_cmd(p, &c2);
            if (is_cmd(c2, n2, "middle")) {
                take_cmd(p, &c2);
                Buf m;
                buf_init(&m);
                read_delim(p, &m);
                buf_puts(o, "<mo stretchy=\"true\" symmetric=\"true\">");
                esc(o, m.data, m.len);
                buf_puts(o, "</mo>");
                buf_free(&m);
                continue;
            }
            if (is_cmd(c2, n2, "right")) {
                take_cmd(p, &c2);
                Buf r;
                buf_init(&r);
                read_delim(p, &r);
                if (r.len) {
                    buf_puts(o, "<mo fence=\"true\" stretchy=\"true\" symmetric=\"true\" form=\"postfix\">");
                    esc(o, r.data, r.len);
                    buf_puts(o, "</mo>");
                }
                buf_free(&r);
            }
            break;
        }
        buf_puts(o, "</mrow>");
        buf_free(&d);
    } else if (n >= 3 && (!strncmp(nm, "big", 3) || !strncmp(nm, "Big", 3))) {
        size_t base = (n >= 4 && (nm[3] == 'g')) ? 4 : 3; /* big / bigg */
        if (n > base + 1 || (n == base + 1 && !strchr("lrm", nm[base]))) {
            emit_error(o, nm - 1, n + 1);
        } else {
            const char *size = base == 3 ? (nm[0] == 'b' ? "1.2em" : "1.8em") : (nm[0] == 'b' ? "2.4em" : "3em");
            Buf d;
            buf_init(&d);
            read_delim(p, &d);
            buf_printf(o, "<mo stretchy=\"true\" symmetric=\"true\" minsize=\"%s\" maxsize=\"%s\">", size, size);
            esc(o, d.data, d.len);
            buf_puts(o, "</mo>");
            buf_free(&d);
        }
    } else if (is_cmd(nm, n, "text") || is_cmd(nm, n, "textrm") || is_cmd(nm, n, "textnormal") || is_cmd(nm, n, "mbox") ||
               is_cmd(nm, n, "hbox") || is_cmd(nm, n, "textup")) {
        read_raw(p, &x);
        emit_text(o, &x, NULL);
    } else if (is_cmd(nm, n, "textbf")) {
        read_raw(p, &x);
        emit_text(o, &x, "font-weight:bold");
    } else if (is_cmd(nm, n, "textit") || is_cmd(nm, n, "emph")) {
        read_raw(p, &x);
        emit_text(o, &x, "font-style:italic");
    } else if (is_cmd(nm, n, "texttt")) {
        read_raw(p, &x);
        emit_text(o, &x, "font-family:monospace");
    } else if (is_cmd(nm, n, "textsf")) {
        read_raw(p, &x);
        emit_text(o, &x, "font-family:sans-serif");
    } else if (is_cmd(nm, n, "operatorname") || is_cmd(nm, n, "operatornamewithlimits")) {
        int star = p->i < p->n && p->s[p->i] == '*';
        if (star) p->i++;
        read_raw(p, &x);
        if (star || n > 12) { /* \operatorname* or \operatornamewithlimits */
            buf_puts(o, "<mo movablelimits=\"true\" form=\"prefix\">");
            esc(o, x.data, x.len);
            buf_puts(o, "</mo>");
            a->kind = K_LIMITFN;
        } else {
            buf_puts(o, "<mi>");
            esc(o, x.data, x.len);
            buf_puts(o, "</mi><mo>&#x2061;</mo>");
        }
        a->fn = 1;
    } else if (is_cmd(nm, n, "overbrace") || is_cmd(nm, n, "underbrace")) {
        read_arg(p, &x);
        int over = nm[0] == 'o';
        buf_puts(o, over ? "<mover>" : "<munder>");
        buf_put(o, x.data, x.len);
        buf_puts(o, over ? "<mo stretchy=\"true\">⏞</mo></mover>" : "<mo stretchy=\"true\">⏟</mo></munder>");
        a->kind = over ? K_OVERBRACE : K_UNDERBRACE;
    } else if (is_cmd(nm, n, "overset") || is_cmd(nm, n, "stackrel") || is_cmd(nm, n, "underset")) {
        read_arg(p, &x);
        read_arg(p, &y);
        const char *tag = nm[0] == 'u' ? "munder" : "mover";
        buf_printf(o, "<%s>", tag);
        buf_put(o, y.data, y.len);
        buf_put(o, x.data, x.len);
        buf_printf(o, "</%s>", tag);
    } else if (is_cmd(nm, n, "xrightarrow") || is_cmd(nm, n, "xleftarrow") || is_cmd(nm, n, "xLeftarrow") ||
               is_cmd(nm, n, "xRightarrow") || is_cmd(nm, n, "xleftrightarrow") || is_cmd(nm, n, "xmapsto")) {
        int below = read_opt(p, &y);
        read_arg(p, &x);
        const char *arrow = is_cmd(nm, n, "xrightarrow") ? "→" : is_cmd(nm, n, "xleftarrow") ? "←"
                            : is_cmd(nm, n, "xLeftarrow") ? "⇐" : is_cmd(nm, n, "xRightarrow") ? "⇒"
                            : is_cmd(nm, n, "xmapsto") ? "↦" : "↔";
        buf_puts(o, below ? "<munderover>" : "<mover>");
        buf_printf(o, "<mo stretchy=\"true\" minsize=\"2em\">%s</mo>", arrow);
        if (below) wrap(o, "<mpadded lspace=\"0.3em\" width=\"+0.6em\"><mrow>", &y, "</mrow></mpadded>");
        wrap(o, "<mpadded lspace=\"0.3em\" width=\"+0.6em\"><mrow>", &x, "</mrow></mpadded>");
        buf_puts(o, below ? "</munderover>" : "</mover>");
    } else if (is_cmd(nm, n, "not")) {
        Atom t;
        parse_atom(p, &t);
        const char *body = buf_cstr(&t.b);
        const char *close = strrchr(body, '<');
        if (close && close > body) { /* put U+0338 COMBINING LONG SOLIDUS OVERLAY inside the last token */
            buf_put(o, body, (size_t)(close - body));
            buf_puts(o, "\xCC\xB8");
            buf_puts(o, close);
        } else {
            emit_mo(o, "/", NULL);
        }
        buf_free(&t.b);
    } else if (is_cmd(nm, n, "textcolor") || is_cmd(nm, n, "colorbox")) {
        read_raw(p, &y);
        read_arg(p, &x);
        const char *c = buf_cstr(&y);
        if (!valid_color(c)) c = "inherit";
        if (nm[5] == 'b') buf_printf(o, "<mpadded style=\"background:%s;padding:0 0.2em\">", c);
        else buf_printf(o, "<mstyle mathcolor=\"%s\" style=\"color:%s\">", c, c);
        buf_put(o, x.data, x.len);
        buf_puts(o, nm[5] == 'b' ? "</mpadded>" : "</mstyle>");
    } else if (is_cmd(nm, n, "boxed") || is_cmd(nm, n, "fbox")) {
        read_arg(p, &x);
        wrap(o, "<menclose notation=\"box\" style=\"border:1px solid currentColor;padding:0.15em 0.25em\"><mrow>", &x,
             "</mrow></menclose>");
    } else if (is_cmd(nm, n, "cancel") || is_cmd(nm, n, "bcancel") || is_cmd(nm, n, "xcancel")) {
        read_arg(p, &x);
        const char *note = nm[0] == 'c' ? "updiagonalstrike" : nm[0] == 'b' ? "downdiagonalstrike"
                                                                             : "updiagonalstrike downdiagonalstrike";
        buf_printf(o, "<menclose notation=\"%s\"><mrow>", note);
        buf_put(o, x.data, x.len);
        buf_puts(o, "</mrow></menclose>");
    } else if (is_cmd(nm, n, "phantom") || is_cmd(nm, n, "hphantom") || is_cmd(nm, n, "vphantom")) {
        read_arg(p, &x);
        wrap(o, "<mphantom>", &x, "</mphantom>");
    } else if (is_cmd(nm, n, "begin")) {
        parse_env(p, o);
    } else if (is_cmd(nm, n, "pmod")) {
        read_arg(p, &x);
        buf_puts(o, "<mspace width=\"0.5em\"></mspace><mo stretchy=\"false\">(</mo><mi>mod</mi><mspace width=\"0.3333em\"></mspace>");
        buf_put(o, x.data, x.len);
        buf_puts(o, "<mo stretchy=\"false\">)</mo>");
    } else if (is_cmd(nm, n, "bmod") || is_cmd(nm, n, "mod")) {
        buf_puts(o, "<mo lspace=\"0.2778em\" rspace=\"0.2778em\">mod</mo>");
    } else if (is_cmd(nm, n, "quad")) {
        emit_space(o, "1em");
    } else if (is_cmd(nm, n, "qquad")) {
        emit_space(o, "2em");
    } else if (is_cmd(nm, n, "enspace") || is_cmd(nm, n, "enskip")) {
        emit_space(o, "0.5em");
    } else if (is_cmd(nm, n, "thinspace")) {
        emit_space(o, "0.1667em");
    } else if (is_cmd(nm, n, "medspace")) {
        emit_space(o, "0.2222em");
    } else if (is_cmd(nm, n, "thickspace")) {
        emit_space(o, "0.2778em");
    } else if (is_cmd(nm, n, "negthinspace")) {
        emit_space(o, "-0.1667em");
    } else if (is_cmd(nm, n, "hspace") || is_cmd(nm, n, "kern") || is_cmd(nm, n, "mkern") || is_cmd(nm, n, "hskip")) {
        if (p->i < p->n && p->s[p->i] == '*') p->i++;
        read_raw(p, &x);
        double v = atof(buf_cstr(&x));
        const char *unit = strpbrk(buf_cstr(&x), "empxu");
        double em = !unit ? 0 : !strncmp(unit, "em", 2) ? v : !strncmp(unit, "ex", 2) ? v * 0.43
                  : !strncmp(unit, "pt", 2) ? v / 10 : !strncmp(unit, "px", 2) ? v / 16 : !strncmp(unit, "mu", 2) ? v / 18 : 0;
        char w[32];
        snprintf(w, sizeof w, "%.3fem", em);
        emit_space(o, w);
    } else if (is_cmd(nm, n, "tag")) {
        int star = p->i < p->n && p->s[p->i] == '*';
        if (star) p->i++;
        read_raw(p, &x);
        buf_puts(o, "<mspace width=\"2em\"></mspace><mtext>");
        if (!star) buf_putc(o, '(');
        esc(o, x.data, x.len);
        if (!star) buf_putc(o, ')');
        buf_puts(o, "</mtext>");
    } else if (is_cmd(nm, n, "label") || is_cmd(nm, n, "ref") || is_cmd(nm, n, "eqref")) {
        read_raw(p, &x);
        if (nm[0] != 'l') {
            buf_puts(o, "<mtext>(");
            esc(o, x.data, x.len);
            buf_puts(o, ")</mtext>");
        }
    } else if (is_cmd(nm, n, "hline") || is_cmd(nm, n, "nonumber") || is_cmd(nm, n, "notag") ||
               is_cmd(nm, n, "displaylimits") || is_cmd(nm, n, "relax") || is_cmd(nm, n, "allowbreak") ||
               is_cmd(nm, n, "nobreak") || is_cmd(nm, n, "mathstrut") || is_cmd(nm, n, "strut") ||
               is_cmd(nm, n, "limits") || is_cmd(nm, n, "nolimits") || is_cmd(nm, n, "right") ||
               is_cmd(nm, n, "middle") || is_cmd(nm, n, "end")) {
        /* nothing to draw */
    } else if (is_cmd(nm, n, "mathop") || is_cmd(nm, n, "mathrel") || is_cmd(nm, n, "mathbin") ||
               is_cmd(nm, n, "mathord") || is_cmd(nm, n, "mathopen") || is_cmd(nm, n, "mathclose") ||
               is_cmd(nm, n, "mathpunct") || is_cmd(nm, n, "mathinner")) {
        read_arg(p, o);
        if (is_cmd(nm, n, "mathop")) a->kind = K_LIMITFN;
    } else {
        emit_error(o, nm - 1, n + 1);
    }
    buf_free(&x);
    buf_free(&y);
}

/* ------------------------------------------------------------------ */
/* atoms and lists                                                    */
/* ------------------------------------------------------------------ */

static int utf8_len(unsigned char c) { return c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4; }

static void parse_atom(TP *p, Atom *a) {
    buf_init(&a->b);
    a->kind = K_ORD;
    a->limits = -1;
    a->fn = 0;
    skip_ws(p);
    if (p->i >= p->n) return;
    if (++p->depth > 64) { /* pathological nesting */
        emit_error(&a->b, "…", strlen("…"));
        p->i = p->n;
        p->depth--;
        return;
    }
    Buf *o = &a->b;
    unsigned char c = (unsigned char)p->s[p->i];
    if (c == '{') {
        p->i++;
        Buf in;
        buf_init(&in);
        parse_list(p, &in, 0);
        if (p->i < p->n && p->s[p->i] == '}') p->i++;
        wrap(o, "<mrow>", &in, "</mrow>");
        buf_free(&in);
    } else if (isdigit(c) || (c == '.' && p->i + 1 < p->n && isdigit((unsigned char)p->s[p->i + 1]))) {
        buf_puts(o, "<mn>");
        while (p->i < p->n && (isdigit((unsigned char)p->s[p->i]) ||
                               (p->s[p->i] == '.' && p->i + 1 < p->n && isdigit((unsigned char)p->s[p->i + 1]))))
            put_utf8(o, styled(p->variant, (unsigned char)p->s[p->i++]));
        buf_puts(o, "</mn>");
    } else if (isalpha(c)) {
        p->i++;
        emit_mi_char(p, o, c);
    } else if (c == '\\') {
        parse_command(p, a);
    } else if (c == '~') {
        p->i++;
        emit_space(o, "0.25em");
    } else if (c == '^' || c == '_' || c == '\'') {
        /* scripts without a base: parse_scripts attaches them to an empty base */
    } else if (c >= 0x80) {
        int L = utf8_len(c);
        if (p->i + (size_t)L > p->n) L = (int)(p->n - p->i);
        unsigned cp = 0;
        if (L == 2) cp = ((c & 0x1Fu) << 6) | (p->s[p->i + 1] & 0x3Fu);
        if (L == 3) cp = ((c & 0x0Fu) << 12) | ((p->s[p->i + 1] & 0x3Fu) << 6) | (p->s[p->i + 2] & 0x3Fu);
        int cjk = cp >= 0x2E80 && cp <= 0x9FFF;
        /* operators typed directly, e.g. − × ÷ ± ≤ → (∂ ∅ ∇ ∞ are ordinary symbols) */
        int op = cp == 0xB1 || cp == 0xB7 || cp == 0xD7 || cp == 0xF7 || (cp >= 0x2190 && cp <= 0x22FF) ||
                 (cp >= 0x27F0 && cp <= 0x27FF) || (cp >= 0x2A00 && cp <= 0x2AFF);
        if (cp == 0x2202 || cp == 0x2205 || cp == 0x2207 || cp == 0x221E) op = 0;
        const char *tag = cjk ? "mtext" : op ? "mo" : "mi";
        buf_printf(o, "<%s>", tag);
        buf_put(o, p->s + p->i, (size_t)L);
        buf_printf(o, "</%s>", tag);
        p->i += (size_t)L;
    } else {
        p->i++;
        switch (c) {
        case '-': emit_mo(o, "−", NULL); break;
        case '*': emit_mo(o, "∗", NULL); break;
        case '(': case ')': case '[': case ']': case '|': case '/': {
            char ch[2] = {(char)c, 0};
            emit_mo(o, ch, "stretchy=\"false\"");
            break;
        }
        case ',': emit_mo(o, ",", "separator=\"true\""); break;
        case '"': buf_puts(o, "<mtext>\"</mtext>"); break;
        default: {
            char ch[2] = {(char)c, 0};
            emit_mo(o, ch, NULL);
        }
        }
    }
    p->depth--;
}

static int at_list_end(TP *p, int in_opt) {
    if (p->i >= p->n) return 1;
    char c = p->s[p->i];
    if (c == '}' || c == '&' || (in_opt && c == ']')) return 1;
    if (c == '\\') {
        const char *nm;
        size_t n = peek_cmd(p, &nm);
        if ((n == 1 && *nm == '\\') || is_cmd(nm, n, "end") || is_cmd(nm, n, "right") || is_cmd(nm, n, "middle") ||
            is_cmd(nm, n, "cr") || is_cmd(nm, n, "newline"))
            return 1;
    }
    return 0;
}

/* Atoms up to the end of the current group / cell (the terminator is left unread). */
static int ahead(const TP *p, const char *w) {
    size_t k = strlen(w);
    return p->n - p->i >= k && !memcmp(p->s + p->i, w, k);
}

static void parse_list(TP *p, Buf *o, int in_opt) {
    for (;;) {
        skip_ws(p);
        if (at_list_end(p, in_opt)) return;
        if (p->s[p->i] == '\\') {
            /* switches that apply to the rest of the group */
            const char *nm;
            size_t n = peek_cmd(p, &nm);
            const char *open = NULL;
            char tmp[96];
            if (is_cmd(nm, n, "displaystyle")) open = "<mstyle displaystyle=\"true\" scriptlevel=\"0\">";
            else if (is_cmd(nm, n, "textstyle")) open = "<mstyle displaystyle=\"false\" scriptlevel=\"0\">";
            else if (is_cmd(nm, n, "scriptstyle")) open = "<mstyle displaystyle=\"false\" scriptlevel=\"1\">";
            else if (is_cmd(nm, n, "scriptscriptstyle")) open = "<mstyle displaystyle=\"false\" scriptlevel=\"2\">";
            else if (is_cmd(nm, n, "color")) {
                take_cmd(p, &nm);
                Buf c;
                buf_init(&c);
                read_raw(p, &c);
                const char *cs = buf_cstr(&c);
                snprintf(tmp, sizeof tmp, "<mstyle mathcolor=\"%s\" style=\"color:%s\">", valid_color(cs) ? cs : "inherit",
                         valid_color(cs) ? cs : "inherit");
                buf_free(&c);
                open = tmp;
                n = 0; /* already consumed */
            }
            if (open) {
                if (n) take_cmd(p, &nm);
                Buf rest;
                buf_init(&rest);
                parse_list(p, &rest, in_opt);
                buf_puts(o, open);
                if (rest.len) buf_put(o, rest.data, rest.len);
                buf_puts(o, "</mstyle>");
                buf_free(&rest);
                return;
            }
        }
        size_t before = p->i;
        Atom a;
        parse_atom(p, &a);
        parse_scripts(p, &a);
        if (a.b.len) buf_put(o, a.b.data, a.b.len);
        buf_free(&a.b);
        if (a.fn) { /* thin space after \sin, \lim … unless a bracket or operator follows */
            skip_ws(p);
            if (!at_list_end(p, in_opt) && !strchr("([|,.;:=+-<>!", p->s[p->i]) && !ahead(p, "\\left") &&
                !ahead(p, "\\big") && !ahead(p, "\\Big"))
                emit_space(o, "0.1667em");
        }
        if (p->i == before) p->i++; /* never loop without progress */
    }
}

void tex_to_mathml(const char *tex, size_t len, int display, Buf *out) {
    TP p = {tex, len, 0, 0, V_NONE};
    Table t = {0};
    parse_table(&p, &t, 1);
    buf_puts(out, display ? "<math display=\"block\">" : "<math>");
    /* the source as an annotation keeps copy & paste of the original TeX possible */
    buf_puts(out, "<semantics><mrow>");
    if (t.n == 1 && t.rows[0].n == 1) {
        Buf *c = &t.rows[0].cells[0];
        if (c->len) buf_put(out, c->data, c->len);
    } else {
        emit_table(out, &t, "rl", 1, 1); /* bare \\ and & at the top level: treat as aligned */
    }
    buf_puts(out, "</mrow><annotation encoding=\"application/x-tex\">");
    esc(out, tex, len);
    buf_puts(out, "</annotation></semantics></math>");
    table_free(&t);
}
