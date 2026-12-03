#!/bin/bash
set -e
cd "$(dirname "$0")"

if ! kpsewhich sn-jnl.cls >/dev/null 2>&1 && [ ! -f "sn-jnl.cls" ]; then
    echo "[+] Downloading Springer Nature official sn-jnl LaTeX template from CTAN..."
    wget -q https://mirrors.ctan.org/macros/latex/contrib/springer-nature.zip -O /tmp/sn.zip || true
    if [ -f /tmp/sn.zip ]; then
        unzip -qo /tmp/sn.zip -d /tmp/sn_extract
        find /tmp/sn_extract -name "sn-jnl.cls" -o -name "sn-mathphys-num.bst" | xargs -I{} cp {} .
        rm -rf /tmp/sn.zip /tmp/sn_extract
    fi
fi

if ! kpsewhich sn-jnl.cls >/dev/null 2>&1 && [ ! -f "sn-jnl.cls" ]; then
    echo "[Notice] sn-jnl.cls not found locally or via CTAN mirror. Place sn-jnl.cls and sn-mathphys-num.bst in paper_vldbj/ and re-run."
    exit 0
fi

python3 - << 'PYEOF'
import re
s = open("main.tex", encoding="utf-8").read()
out = s
out = out.replace(r"\documentclass[10pt,twocolumn]{article}", r"\documentclass[pdflatex,sn-mathphys-num,iicol]{sn-jnl}")
for drop in [
    r"\usepackage[letterpaper,margin=0.68in,columnsep=0.22in]{geometry}",
    r"\usepackage{fancyhdr}",
    r"\usepackage{titlesec}",
    r"\usepackage[font=small,labelfont=bf]{caption}",
    r"\titleformat{\section}{\large\bfseries}{\thesection}{0.6em}{}",
    r"\titleformat{\subsection}{\normalsize\bfseries}{\thesubsection}{0.5em}{}",
    r"\titleformat{\subsubsection}{\normalsize\itshape}{\thesubsubsection}{0.5em}{}",
    r"\pagestyle{fancy}",
    r"\fancyhf{}",
    r"\fancyhead[L]{\footnotesize\itshape Statically Verified Native Execution for Zero-Copy Data Decoders}",
    r"\fancyhead[R]{\footnotesize\thepage}",
    r"\renewcommand{\headrulewidth}{0.4pt}",
]:
    out = out.replace(drop + "\n", "")

# Convert custom twocolumn title/abstract block to official sn-jnl \title, \author, \abstract, \keywords, \maketitle
m_abs = re.search(r"\\noindent\\textbf\{Abstract\.\}\\quad\s*(.*?)\s*\\vspace\{6pt\}\s*\\noindent\\textbf\{Keywords\.\}\\quad\s*(.*?)\s*\\end\{quote\}", out, re.S)
assert m_abs, "Could not locate Abstract/Keywords block"
abs_txt = m_abs.group(1).strip()
kw_txt  = m_abs.group(2).strip().replace(r" $\cdot$ ", ", ")

sn_front = (
    "\\title[Statically Verified Native Execution for Zero-Copy Data Decoders]"
    "{Breaking the Sandbox: Statically Verified Native Execution for Zero-Copy Columnar Data Decoders}\n\n"
    "\\author*[1]{\\fnm{Anonymous} \\sur{Author(s)}}\n"
    "\\affil[1]{\\orgname{Anonymous Institution}}\n\n"
    "\\abstract{" + abs_txt + "}\n\n"
    "\\keywords{" + kw_txt + "}\n\n"
    "\\maketitle\n"
)
out = re.sub(r"\\twocolumn\[\s*\\begin\{@twocolumnfalse\}.*?\\end\{@twocolumnfalse\}\s*\]", lambda _: sn_front, out, count=1, flags=re.S)
out = out.replace(r"\bibliographystyle{plain}", r"\bibliographystyle{sn-mathphys-num}")
open("main_snjnl.tex", "w", encoding="utf-8").write(out)
print("[OK] Generated official Springer Nature manuscript: paper_vldbj/main_snjnl.tex")
PYEOF

pdflatex -interaction=nonstopmode main_snjnl.tex >/dev/null
bibtex main_snjnl >/dev/null
pdflatex -interaction=nonstopmode main_snjnl.tex >/dev/null
pdflatex -interaction=nonstopmode main_snjnl.tex >/dev/null
pdfinfo main_snjnl.pdf | grep -E "Pages|Page size|File size"
grep -E "Warning|Error|Overfull|Undefined|Fatal" main_snjnl.log | head -n 20 || echo "[PASS] sn-jnl compiled cleanly!"
