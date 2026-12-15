#!/usr/bin/env python3
"""Build the Google Colab notebook that refreshes BetterTools signatures
and offsets for a new ``libminecraftpe.so`` placed on Google Drive.

The extractor script (``extract_signatures.py``, next to this file) is
embedded into the notebook (base64) so the notebook is self-contained:
opening it in Colab only needs the same Google account that owns
``libminecraftpe.so`` on Drive - no repository clone is required, although
the notebook clones the repo when possible and always prefers those files.

Usage::

    python3 scripts/build_colab_notebook.py
    # writes scripts/BetterTools_Signatures_Offsets_Colab.ipynb
"""

from __future__ import annotations

import argparse
import base64
import json
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO_ID = "github.com/VENOM-P2-GM/BetterTools"


def md(source: str) -> dict:
    return {
        "cell_type": "markdown",
        "metadata": {},
        "source": source.splitlines(keepends=True),
    }


def code(source: str) -> dict:
    return {
        "cell_type": "code",
        "execution_count": None,
        "metadata": {},
        "outputs": [],
        "source": source.splitlines(keepends=True),
    }


def build_notebook(extractor_source: bytes) -> dict:
    encoded = base64.b64encode(extractor_source).decode("ascii")
    # Wrap at 100 chars with explicit concatenation for a readable cell.
    chunks = [encoded[i:i + 100] for i in range(0, len(encoded), 100)]
    encoded_literal = "\n".join(f'    "{chunk}"' for chunk in chunks)

    cells = [
        md(
            "# تحديث Signatures و Offsets لـ BetterTools من `libminecraftpe.so`\n"
            "\n"
            "النوت‑بوك ده بيشغّل أداة `extract_signatures.py` على ملف `libminecraftpe.so` "
            "الموجود على Google Drive بتاعك، وبيعمل:\n"
            "\n"
            "1. **فحص كل الـ signatures الحالية** (230 pattern في `Signatures.cpp`) على نسخة اللعبة الجديدة.\n"
            "2. **توليد patterns جديدة تلقائياً** للّي اتغيّر، بشرط إن الـ match الجديد يكون وحيد (unique) في الملف كله — "
            "الطريقة: بحث «مُرخّى» يمسح الـ registers والـ immediates المتغيّرة في تعليمات ARM64 المعروفة، وبعدين توليد pattern "
            "من البايتات الجديدة مع تمويه (wildcard) التعليمات الـ PC-relative.\n"
            "3. **تقرير Offsets**: الأداة لا تُغيّر الـ offsets تلقائياً (لأن تأكيد الـ struct offsets في ملف stripped محتاج مراجعة يدوية)، "
            "لكنها تطلّع دليلًا: كل offset قيمته لسه مستخدمة داخل الدوال المرتبطة بيها؟ ولا فيه offset قريب (+/-0x40) ظهر مكانه؟\n"
            "4. **استخراج نسخة اللعبة** (version strings) وبصمة الملف (Build ID).\n"
            "\n"
            "**الخطوات:** افتح النوت‑بوك ده في Google Colab بنفس حساب Google اللي عليه الملف في Drive، "
            "وبعدين `Runtime ← Run all` وشغّل الخلايا بالترتيب. النتائج هتروح لمجلد `BetterTools_updates` جنب الملف في Drive.\n"
            "\n"
            "> ⚠️ ملف `Signatures.updated.cpp` الناتج مرشّح (candidate): راجعه وجرّبه على الجهاز قبل أي commit أو release.\n"
        ),
        md(
            "## 1. ربط Google Drive والعثور على `libminecraftpe.so`\n"
            "\n"
            "لو الملف مش في الجذر، الخلية بتبحث عنه تلقائياً في كل My Drive وتختار أحدث نسخة (حسب تاريخ التعديل)."
        ),
        code(
            "import os\n"
            "from pathlib import Path\n"
            "\n"
            "DRIVE_ROOT = Path(os.environ.get('BETTERTOOLS_DRIVE_ROOT', '/content/drive/MyDrive'))\n"
            "\n"
            "try:\n"
            "    from google.colab import drive\n"
            "    drive.mount('/content/drive')\n"
            "except Exception as exc:  # running outside Colab (local test)\n"
            "    print('Colab Drive mount skipped:', exc)\n"
            "\n"
            "# عدّل المسار ده يدوياً لو عايز ملف معيّن\n"
            "SO_PATH_OVERRIDE = None  # مثال: '/content/drive/MyDrive/libminecraftpe.so'\n"
            "\n"
            "if SO_PATH_OVERRIDE:\n"
            "    SO_PATH = Path(SO_PATH_OVERRIDE)\n"
            "else:\n"
            "    matches = [p for p in DRIVE_ROOT.rglob('libminecraftpe.so') if p.is_file()]\n"
            "    if not matches:\n"
            "        raise FileNotFoundError(\n"
            "            'libminecraftpe.so غير موجود في My Drive. ارفعه الأول، '\n"
            "            'أو افتح Colab بنفس حساب Google، أو حدّد SO_PATH_OVERRIDE يدوياً.')\n"
            "    matches.sort(key=lambda p: p.stat().st_mtime, reverse=True)\n"
            "    SO_PATH = matches[0]\n"
            "\n"
            "print('تم العثور على الملف:', SO_PATH)\n"
            "print('الحجم:', SO_PATH.stat().st_size, 'bytes')\n"
        ),
        md(
            "## 2. جلب ملفات الريبو (`Signatures.cpp` + هيدرز الـ offsets)\n"
            "\n"
            "النوت‑بوك بيحاول `git clone` للريبو، ولو الشبكة/الـ git ما اشتغلوش بيحمّل الملفات المطلوبة من GitHub مباشرة. "
            "لو عندك نسخة محلية من الريبو على Drive، حدّد `REPO_DIR_OVERRIDE` وسيب الباقي."
        ),
        code(
            "import subprocess\n"
            "import urllib.request\n"
            "\n"
            "REPO_DIR_OVERRIDE = None  # مثال: '/content/drive/MyDrive/BetterTools'\n"
            "REPO_DIR = Path('/content/BetterTools')\n"
            "SIG_REL = 'src/sdk/memory/Signatures.cpp'\n"
            "OFFSETS_REL = 'include/bettertools/sdk/offsets'\n"
            "RAW_BASE = 'https://raw.githubusercontent.com/VENOM-P2-GM/BetterTools/main'\n"
            "\n"
            "\n"
            "def repo_ready(path):\n"
            "    return (path / SIG_REL).is_file() and (path / OFFSETS_REL).is_dir()\n"
            "\n"
            "\n"
            "if REPO_DIR_OVERRIDE and repo_ready(Path(REPO_DIR_OVERRIDE)):\n"
            "    REPO_DIR = Path(REPO_DIR_OVERRIDE)\n"
            "elif not repo_ready(REPO_DIR):\n"
            "    clone = subprocess.run(\n"
            "        ['git', 'clone', '--depth', '1',\n"
            "         'https://github.com/VENOM-P2-GM/BetterTools.git', str(REPO_DIR)],\n"
            "        capture_output=True, text=True)\n"
            "    print(clone.stdout[-500:], clone.stderr[-500:])\n"
            "    if clone.returncode != 0 or not repo_ready(REPO_DIR):\n"
            "        print('git clone فشل، بنجرّب التحميل المباشر من GitHub...')\n"
            "        files = [SIG_REL] + [f'{OFFSETS_REL}/{n}.hpp' for n in\n"
            "                 ('Core', 'Entity', 'Inventory', 'Network', 'Render', 'Skin', 'UI', 'World')]\n"
            "        for rel in files:\n"
            "            dest = REPO_DIR / rel\n"
            "            dest.parent.mkdir(parents=True, exist_ok=True)\n"
            "            urllib.request.urlretrieve(f'{RAW_BASE}/{rel}', dest)\n"
            "\n"
            "if not repo_ready(REPO_DIR):\n"
            "    raise FileNotFoundError(\n"
            "        'ملفات الريبو مش موجودة. انسخ مجلد الريبو على Drive وحدّد REPO_DIR_OVERRIDE فوق.')\n"
            "\n"
            "print('الريبو جاهز في:', REPO_DIR)\n"
        ),
        md(
            "## 3. كتابة أداة الاستخراج\n"
            "\n"
            "الأداة مضمّنة جوه النوت‑بوك (نفس الملف الموجود في الريبو: `scripts/extract_signatures.py`) "
            "عشان النوت‑بوك يشتغل لوحده. لو عدّلت الأداة في الريبو لاحقاً، شغّل `build_colab_notebook.py` تاني وارفع النوت‑بوك الجديد."
        ),
        code(
            "import base64\n"
            "\n"
            "_EXTRACTOR_B64 = (\n"
            + encoded_literal + "\n"
            ")\n"
            "\n"
            "EXTRACTOR_PATH = Path('/content/extract_signatures.py')\n"
            "EXTRACTOR_PATH.write_bytes(base64.b64decode(_EXTRACTOR_B64))\n"
            "print('تمت كتابة الأداة:', EXTRACTOR_PATH,\n"
            "      EXTRACTOR_PATH.stat().st_size, 'bytes')\n"
        ),
        md(
            "## 4. التشغيل على `libminecraftpe.so`\n"
            "\n"
            "بياخد غالباً من دقيقة لخمس دقايق حسب سرعة Drive. الناتج في `/content/bettertools_update_output`:\n"
            "\n"
            "- `report.md` — ملخص الـ signatures (اتصلحت كام؟ ولسه كام محتاج مراجعة يدوية؟)\n"
            "- `Signatures.updated.cpp` — نسخة من `Signatures.cpp` بالـ patterns الجديدة الوحيدة الـ match (RELAXED_UNIQUE)\n"
            "- `offsets_report.md` — دليل مراجعة الـ offsets (FOUND / NOT_FOUND + الـ neighbours)\n"
            "- `results.json` — كل التفاصيل بصيغة JSON\n"
        ),
        code(
            "import subprocess\n"
            "import sys\n"
            "\n"
            "OUT_DIR = Path('/content/bettertools_update_output')\n"
            "OUT_DIR.mkdir(parents=True, exist_ok=True)\n"
            "\n"
            "cmd = [sys.executable, str(EXTRACTOR_PATH),\n"
            "       '--so', str(SO_PATH),\n"
            "       '--repo', str(REPO_DIR),\n"
            "       '--out-dir', str(OUT_DIR), '--manual-find']\n"
            "print(' '.join(cmd))\n"
            "proc = subprocess.run(cmd)\n"
            "print('exit code:', proc.returncode,\n"
            "      '(2 = مفيش ولا signature اتلاقت، غالباً الملف غلط أو نسخة مختلفة تماماً)')\n"
            "assert (OUT_DIR / 'results.json').is_file(), 'التشغيل فشل: مفيش results.json'\n"
            "print('تم. النتائج في:', OUT_DIR)\n"
        ),
        md(
            "## 5. المرشحات اليدوية للـ signatures الفاضية (من غير IDA/Ghidra)\n"
            "\n"
            "للـ signatures اللي مالهاش pattern أصلًا (حاليًا `RaknetUpdate` و`ItemInHandRenderOffhandItem`)، "
            "الأداة بتدوّر على الدالة بنفسها جوه Colab بثلاث طرق: أسماء الـ dynamic symbols، ومراجع النصوص اللي فيها كلمات مفتاحية "
            "(مثل `offhand`)، وتحليل الجوار (دوال قريبة من دوال مشابهة محسومة وبتستدعي نفس الـ callees). "
            "الخلية دي بتعرض أعلى مرشّح لكل واحدة مع أدلته والـ pattern المقترح — اقراها وابعت الـ report زي ما هو، والمراجعة والتطبيق بيتم برّه."
        ),
        code(
            "import json\n"
            "\n"
            "data_manual = json.loads((OUT_DIR / 'results.json').read_text(encoding='utf-8'))\n"
            "for sid, candidates in data_manual.get('manual_candidates', {}).items():\n"
            "    print('===', sid, '===')\n"
            "    for cand in candidates[:3]:\n"
            "        print(f\"  VA {cand['va']:#x} score {cand['score']}\")\n"
            "        for ev in cand['evidence']:\n"
            "            print('    -', ev)\n"
            "        if cand.get('pattern'):\n"
            "            print('    pattern:', cand['pattern'])\n"
            "    if not candidates:\n"
            "        print('  (لا مرشحات)')\n"
            "\n"
            "summary_path = OUT_DIR / 'manual_summary.md'\n"
            "if summary_path.is_file():\n"
            "    print(summary_path.read_text(encoding='utf-8')[:10000])\n"
        ),
        md(
            "## 6. نسخ النتائج إلى Drive وعرض الملخص"
        ),
        code(
            "import json\n"
            "import shutil\n"
            "from datetime import datetime\n"
            "\n"
            "stamp = datetime.now().strftime('%Y%m%d_%H%M')\n"
            "DEST_DIR = SO_PATH.parent / 'BetterTools_updates' / stamp\n"
            "if DEST_DIR.exists():\n"
            "    shutil.rmtree(DEST_DIR)\n"
            "shutil.copytree(OUT_DIR, DEST_DIR)\n"
            "print('اتنسخت النتائج إلى:', DEST_DIR)\n"
            "\n"
            "data = json.loads((OUT_DIR / 'results.json').read_text(encoding='utf-8'))\n"
            "print('Build ID:', data['meta']['build_id'])\n"
            "print('حالات الـ signatures:', data['signature_counts'])\n"
            "print('أعلى نسخ لعبة مرشّحة:',\n"
            "      [(c['version'], c['count']) for c in data['version_candidates'][:3]])\n"
            "print('حالات الـ offsets:', data['offsets_summary'])\n"
            "applied = [s['id'] for s in data['signatures'] if s['status'] == 'RELAXED_UNIQUE']\n"
            "print('Patterns اتحدّثت تلقائياً:', len(applied))\n"
            "for sid in applied:\n"
            "    print(' -', sid)\n"
        ),
        md(
            "## الخطوات التالية\n"
            "\n"
            "1. افتح `report.md` من مجلد `BetterTools_updates` في Drive: شوف قسم **`Manual finder candidates`** للـ signatures "
            "الفاضية — المرشّح الأعلى في كل واحدة مكتوب مع أدلته (dynsym / string xrefs / shared callees مسماة) والـ pattern الجاهز. "
            "وقسم **`Manual queue`** فيه أي signatures تانية ما قدرتش الأداة تلاقي لها مقابل وحيد.\n"
            "2. في `offsets_report.md` ركّز على الـ offsets بحالة **`NOT_FOUND`** — عمود `neighbours` بيوريك القيم القريبة "
            "اللي ظهرت فعلاً جوه الدوال المرتبطة، ودي أقوى مرشّحات الـ offsets المزاحة. أكّد كل تغيير في IDA/Ghidra قبل ما تعدّل الهيدرز.\n"
            "3. ابعت الملفات دي هنا في المحادثة (أو ارفعها على Drive واديني اللينك): `report.md` + `results.json` + "
            "`Signatures.updated.cpp` + اقتراحات تعديل الـ offsets اللي أكّدتها — وهطبّقها على الريبو (مع تحديث `Version.hpp` "
            "و`lip.toml` و`CHANGELOG.md`) بعد المراجعة.\n"
            "\n"
            "> ملحوظة: مش محتاج لاب توب ولا IDA/Ghidra خالص — كل التحليل (بما فيه البحث اليدوي) بيتم هنا في Colab من الموبايل، "
            "\n"
            "> والنوت‑بوك بيقرأ الملف من Drive مباشرةً (`drive.mount`)، فمش محتاج ترفع الملف في أي حتة تانية. "
            "والتشغيل من الأول للآخر آمن وقابل للتكرار — بيكتب في مجلد جديد كل مرة.\n"
        ),
    ]

    return {
        "cells": cells,
        "metadata": {
            "colab": {"provenance": []},
            "kernelspec": {"display_name": "Python 3", "name": "python3"},
            "language_info": {"name": "python"},
        },
        "nbformat": 4,
        "nbformat_minor": 0,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--out",
        default=str(HERE / "BetterTools_Signatures_Offsets_Colab.ipynb"),
        help="output notebook path (default: next to this script)")
    args = parser.parse_args()

    extractor = HERE / "extract_signatures.py"
    notebook = build_notebook(extractor.read_bytes())
    out = Path(args.out)
    out.write_text(json.dumps(notebook, indent=1, ensure_ascii=False),
                   encoding="utf-8")
    print(f"wrote {out} ({out.stat().st_size} bytes, {len(notebook['cells'])} cells)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
