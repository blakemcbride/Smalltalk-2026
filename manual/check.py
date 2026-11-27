#!/usr/bin/env python3
r"""
Lint the manual's LaTeX for the mistakes this book keeps making.

\ct is \lstinline, so its argument is VERBATIM: a backslash escape inside it
prints the backslash, and a newline inside it is a hard error.  Both are easy
to write by habit and neither is obvious in the output, so they are checked
here rather than discovered in a PDF.

\ctp is the opposite problem.  It is ordinary text in a typewriter font, for
the places \lstinline cannot go, and TeX therefore reads its argument: a bare
~ is a non-breaking space and the tilde DISAPPEARS, \~{} and \^{} are accent
commands and set as raised accents rather than the ASCII characters, and ' is
a curly closing quote and not the quote a Smalltalk string literal is written
with.  Every one of those silently prints a character the reader cannot type
and the compiler will not accept, so they are checked too.  (>> and -- would
ligature into a guillemet and an en dash; \DisableLigatures in preamble.tex
handles those, which is why they are not listed here.)

A listing that folds is the third kind.  breaklines=true in preamble.tex
lets a long line wrap onto a second, with an arrow, and the PDF reads fine;
but copy that statement out of the PDF into a workspace and the fold is a
line break, one statement has become two, and a one-line-at-a-time doit
stops on the first with "Argument expected".  So every line inside a
listing environment is held to the width that fits.  The width is measured,
not computed -- Inconsolata at its 0.94 scale in this measure sets 92
columns and folds 93 -- and it is the same for st and sh.
"""
import re, sys, glob

bad = []
for f in sorted(glob.glob('chapters/*.tex')):
    text = open(f).read()
    for m in re.finditer(r'\\ctp?\{', text):
        i, depth, broke = m.end(), 1, False
        while i < len(text) and depth:
            ch = text[i]
            if ch == '{':
                depth += 1
            elif ch == '}':
                depth -= 1
            elif ch == '\n':
                broke = True
                break
            i += 1
        line = text[:i].count('\n') + 1
        verbatim = not text[m.start():m.end()].startswith('\\ctp')
        if broke:
            bad.append((f, line, 'spans a line', ''))
            continue
        arg = text[m.end():i - 1]
        if verbatim and re.search(r'\\[\\&$_#%^{}]', arg):
            bad.append((f, line, 'escaped char inside verbatim \\ct', arg))
        if '\\ct' in arg:
            bad.append((f, line, 'nested \\ct', arg))

# \ct with a delimiter other than a brace -- \ct|...| -- is lstinline too,
# and a line break before the closing delimiter is the same hard error.
for f in sorted(glob.glob('chapters/*.tex')):
    for n, line in enumerate(open(f), 1):
        for m in re.finditer(r'\\ct([^{a-zA-Z\s])', line):
            if m.group(1) not in line[m.end():]:
                bad.append((f, n, '\\ct' + m.group(1) + ' spans a line', line.strip()[:60]))

# \ctp takes a braced argument, not lstinline delimiters.
for f in sorted(glob.glob('chapters/*.tex')):
    for n, line in enumerate(open(f), 1):
        if '\\ctp|' in line:
            bad.append((f, n, '\\ctp with | delimiters (it takes braces)', line.strip()))

for f in sorted(glob.glob('chapters/*.tex')):
    for n, line in enumerate(open(f), 1):
        if re.search(r'\\item\[\\ct[|{]', line):
            bad.append((f, n, '\\ct inside an \\item label (use \\ctp)', line.strip()[:60]))

#  Characters \ctp cannot set as themselves.  The replacement is \ct, which
#  is verbatim, unless the site is a moving argument -- a section title or an
#  \item label -- and then the character has to be spelled with the T1 symbol
#  command: \textasciitilde, \textasciicircum, \textquotesingle.
CTP_TRAPS = (
    (r'(?<!\\)~',      'bare ~ in \\ctp (sets as a non-breaking space; the tilde vanishes)'),
    (r'\\~',           r'\~ in \ctp (an accent, not an ASCII tilde) -- use \ct or \textasciitilde'),
    (r'\\\^',          r'\^ in \ctp (an accent, not a caret) -- use \ct or \textasciicircum'),
    (r"'",             "' in \\ctp (sets as a curly quote) -- use \\ct or \\textquotesingle"),
)
for f in sorted(glob.glob('chapters/*.tex')):
    text = open(f).read()
    for m in re.finditer(r'\\ctp\{', text):
        i, depth = m.end(), 1
        while i < len(text) and depth:
            if text[i] == '{':
                depth += 1
            elif text[i] == '}':
                depth -= 1
            i += 1
        arg = text[m.end():i - 1]
        for pattern, why in CTP_TRAPS:
            if re.search(pattern, arg):
                bad.append((f, text[:m.start()].count('\n') + 1, why, arg))

LISTING_WIDTH = 92
TABSIZE = {'st': 4, 'sh': 8, 'plain': 4}
for f in sorted(glob.glob('chapters/*.tex')):
    env = None
    for n, line in enumerate(open(f), 1):
        m = re.match(r'\\(begin|end)\{(st|sh|plain)\}', line)
        if m:
            env = m.group(2) if m.group(1) == 'begin' else None
            continue
        if env is None:
            continue
        width = len(line.rstrip('\n').expandtabs(TABSIZE[env]))
        if width > LISTING_WIDTH:
            bad.append((f, n, f'listing line of {width} columns folds in the PDF (limit {LISTING_WIDTH})', line.strip()[:60]))

#  An answer the book prints is a doctest.  A listing line that ends in a
#  comment whose answer -- the text before any ` -- ' gloss -- is a literal
#  (a number, a String, a Symbol, a Character, true, false, nil, a Point, an
#  Association) has to have a doctest in examples/ManualExamples.class.st
#  with that answer whose expression holds the line's own, spaces aside.
#  `make verify' runs the doctests; this is what keeps them the book's.  A
#  doctest of the same claim in other words is not enough, because nothing
#  then says the words the reader sees are right.  The few that cannot run
#  without a server or a model are named here, with why.
NOT_A_DOCTEST = {
    ('chapters/19-serving-http.tex', 'Client receiveUpTo: 100.'):
        'a reply from the server the listing started',
    ('chapters/20-language-models.tex',
     "(Embedder embed: 'Cats sleep sixteen hours a day.') size"):
        'needs an embedding model',
    ('chapters/27-parallel-smalltalk.tex', '^Cache'):
        'a fragment of a method, showing a fault',
}
LITERAL = re.compile(r"""^(?:
    -?\d+r[0-9A-Za-z]+ | -?\d+(?:\.\d+)?(?:e-?\d+)? | \(?-?\d+/\d+\)? |
    '(?:[^']|'')*' | \#[A-Za-z_][\w:]* | \#'[^']*' | true | false | nil |
    \$\S | -?\d+@-?\d+ | \#\w+->\S+ )$""", re.X)

def bare(text):
    text = re.sub(r'\s+', '', text).rstrip('.')
    while text.startswith('(') and text.endswith(')') and text.count('(') == 1:
        text = text[1:-1]
    return text

examples = open('examples/ManualExamples.class.st', encoding='utf-8').read()
doctests = [(re.sub(r'\s+', '', m.group(1)).replace('""', '"'), bare(m.group(2)))
            for m in re.finditer(r'"([^"]*(?:""[^"]*)*?)>>>\s*((?:[^"]|"")*)"',
                                 examples)]
for f in sorted(glob.glob('chapters/*.tex')):
    env = None
    for n, line in enumerate(open(f, encoding='utf-8'), 1):
        m = re.match(r'\\(begin|end)\{st\}', line)
        if m:
            env = m.group(1) == 'begin'
            continue
        if not env:
            continue
        m = re.match(r'^(.*?\S)\s+"([^"]*)"\s*$', line.rstrip('\n'))
        if not m:
            continue
        answer = re.split(r'\s+--\s|\s{2,}|,\s+(?=[a-z])', m.group(2).strip())[0]
        if not LITERAL.match(answer.strip()):
            continue
        if (f, m.group(1).strip()) in NOT_A_DOCTEST:
            continue
        expression = re.sub(r'\s+', '', m.group(1)).rstrip('.')
        if not any(want == bare(answer) and expression in got
                   for got, want in doctests):
            bad.append((f, n, 'an answer the book prints with no doctest in '
                        'examples/ManualExamples.class.st', line.strip()[:60]))

#  The manual is in the present tense: it says what the system does, and
#  leaves what this system used to do, and when it was mended, to the source
#  comments and doc/CONCURRENCY.md.  Contrast with 1983's behaviour is fine;
#  narrating Smalltalk-2026's own past is not.  These phrases are the ones
#  that narration has been written in.  `used to' after a form of `be' is a
#  purpose -- `is used to look up' -- and not history; the pattern skips it.
#  Prose only: a listing quotes what it quotes.
HISTORY = re.compile(r"""(?ix)
    (?<!\bis\ )(?<!\bare\ )(?<!\bwas\ )(?<!\bwere\ )(?<!\bbe\ )(?<!\bbeen\ )
        \bused\ to\b
  | \buntil\ an\ audit\b | \b(?:both|all|each)\ (?:is|are)\ fixed\b
  | \b(?:is|are|was|were)\ now\ fixed\b
  | \bolder\ image\b | \bfound\ by\ (?:the|a|an)\ (?:demo|browser|audit)\b
  | \bonce\ meant\b | \bnow\ refuses\b | \bspellings\ now\b
  | \baddress\ now\b | \bno\ longer\ (?:does|did|needs)\b
  | \bspent\ (?:weeks|days|months|years|a\ long\ time)\b
  | \bfor\ a\ while,?\ because\b | \buntil\ it\ did\b
  | \bfound\ out\ later\b
  | \b(?:which|that)\ now\ [a-z]+s\b | \bown\ now\b | \bwere\ found\b
  | \bfor\ (?:weeks|months|years)\b | \bbit\ the\b | \bfound\ while\b
  | \b(?:was|were)\ split\b""")
#  A phrase list catches the last offence and not the next, so narration
#  is also looked for by its shape: one of the things that test this
#  system -- a gate, a suite, a test, the sanitizer, an audit -- as the
#  subject of a verb in the past tense: `the server's gates enforced',
#  `ThreadSanitizer found two races', `the tests found'.  `tests that
#  stopped being found' describes a count in the present, and the names in
#  \label and \ref are not prose.
PAST = re.compile(r"""(?ix)
    \b(?:gates?|suites?|tests?|ThreadSanitizer|sanitizers?|audits?)\b
    [^.;:]{0,40}?
    (?<!being\ )\b(?:found|enforced|added|caught|exposed|showed|turned\ up)\b""")
for f in sorted(glob.glob('chapters/*.tex')):
    env = None
    for n, line in enumerate(open(f, encoding='utf-8'), 1):
        m = re.match(r'\\(begin|end)\{(st|sh|plain)\}', line)
        if m:
            env = m.group(1) == 'begin'
            continue
        if env:
            continue
        prose = re.sub(r'\\(?:label|ref|pageref)\{[^}]*\}', '', line)
        m = HISTORY.search(prose) or PAST.search(prose)
        if m:
            bad.append((f, n, 'history in the manual (present tense only): '
                        + repr(m.group(0)), line.strip()[:60]))

for f, line, why, arg in bad:
    print(f'{f}:{line}: {why}  {arg}')
sys.exit(1 if bad else 0)
