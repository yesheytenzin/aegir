#!/bin/sh
# Lightweight docs consistency check: required M3 docs exist and relative
# markdown links resolve to files in the repository.
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
cd "$ROOT"
python3 - <<'PY'
import pathlib, re, sys
root = pathlib.Path('.').resolve()
required = [
    'README.md', 'CHANGELOG.md', 'CONTRIBUTING.md', 'SECURITY.md', 'VERSION',
    'spec/modules.md', 'spec/packages.md', 'spec/style.md', 'spec/tooling.md',
    'spec/stdlib.md', 'spec/contracts.md', 'spec/diagnostics.md',
    'spec/version.md', 'spec/features.toml', 'spec/budgets.toml',
    'docs/reference/cli.md', 'docs/reference/errors.md',
    'docs/reference/language.md', 'docs/reference/coverage.md',
    'docs/reference/stdlib/index.md',
    'docs/internals/debugging.md', 'docs/internals/security.md',
    'docs/internals/trusted-core.md', 'docs/internals/release-process.md',
    'docs/internals/unsafe-audit.md', 'docs/internals/pipeline.md',
    'docs/internals/abi.md', 'docs/internals/tools.md',
    'docs/internals/packages.md', 'docs/internals/lsp.md',
    'docs/guide/migration/0.5.0-m4.md', 'docs/rfcs/README.md',
    'examples/tour/m3_tour.agr', 'examples/README.md',
    'grammar/tree-sitter/grammar.js', 'editors/README.md',
]
missing = [p for p in required if not (root / p).is_file()]
if missing:
    print('check-docs: missing required docs: ' + ', '.join(missing), file=sys.stderr)
    sys.exit(1)
files = [root / 'README.md', root / 'CONTRIBUTING.md', root / 'SECURITY.md',
         root / 'CHANGELOG.md']
files += sorted((root / 'docs').rglob('*.md'))
link_re = re.compile(r'\[[^\]]*\]\(([^)\s]+)')
bad = []
for f in files:
    text = f.read_text(encoding='utf-8')
    # strip fenced code blocks and inline code spans
    text = re.sub(r'```.*?```', '', text, flags=re.S)
    text = re.sub(r'`[^`\n]*`', '', text)
    for m in link_re.finditer(text):
        target = m.group(1).strip()
        if target.startswith(('http://', 'https://', 'mailto:', '#')):
            continue
        target = target.split('#', 1)[0]
        if not target:
            continue
        target = target.replace('%20', ' ')
        dest = (f.parent / target).resolve()
        try:
            dest.relative_to(root)
        except ValueError:
            bad.append(f'{f.relative_to(root)}: link escapes repo: {m.group(1)}')
            continue
        if not dest.exists():
            bad.append(f'{f.relative_to(root)}: broken link: {m.group(1)}')
if bad:
    print('check-docs: broken links:', file=sys.stderr)
    for b in bad:
        print('  ' + b, file=sys.stderr)
    sys.exit(1)
print('check-docs: OK')
PY
