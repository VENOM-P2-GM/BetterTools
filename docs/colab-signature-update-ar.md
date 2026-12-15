# تحديث الـ Signatures والـ Offsets لنسخة جديدة من `libminecraftpe.so`

الدليل ده بيشرح إزاي نطلّع signatures و offsets جديدة من ملف `libminecraftpe.so`
الموجود على Google Drive، باستخدام Google Colab (الملف حجمه ~343MB فمش
عملي ننزّله ونحلّله محليًا؛ في Colab بيتقرأ مباشرة من Drive بعد `drive.mount`).

## الطريقة السريعة (Colab)

1. افتح [`scripts/BetterTools_Signatures_Offsets_Colab.ipynb`](../scripts/BetterTools_Signatures_Offsets_Colab.ipynb)
   في Google Colab **بنفس حساب Google** اللي عليه الملف في Drive.
   (النوت‑بوك مرفوع كمان على Drive باسم `BetterTools_Signatures_Offsets_Colab.ipynb`.)
2. من القائمة: `Runtime ← Run all`، وسيب الخلايا تشتغل بالترتيب.
   الخلية الأولى هتركّب Drive وتدور على `libminecraftpe.so` (لو فيه أكتر من نسخة، بتختار الأحدث حسب تاريخ التعديل).
3. النتائج هتلاقيها في Drive في مجلد جديد:
   `BetterTools_updates/<التاريخ_والوقت>/` جنب الملف الأصلي، وبيعرض ملخص في نهاية النوت‑بوك.

## الطريقة المحلية (CLI)

لو الملف نازل عندك على الجهاز:

```sh
python3 scripts/extract_signatures.py \
  --so /path/to/libminecraftpe.so \
  --repo . \
  --out-dir bettertools_update_output
```

الأداة pure Python (من غير أي مكتبات إلزامية)؛ لو NumPy موجود (هو موجود افتراضيًا في Colab)
بيتستخدم بس لتسريع مسح الـ offsets.

## النتائج

| الملف | الوصف |
|---|---|
| `report.md` | ملخص كل signature: الحالة، والعنوان (VA)، والـ patterns القديمة/الجديدة، ونسخ اللعبة المرشّحة (version strings) وبصمة الملف (Build ID). |
| `Signatures.updated.cpp` | نسخة من `src/sdk/memory/Signatures.cpp` فيها الـ patterns اللي اتحدّثت تلقائيًا بس. **Candidate** — راجعه قبل ما تعمله commit. |
| `offsets_report.md` | دليل مراجعة كل offset ثابت في الهيدرز (انظر «الـ Offsets» تحت). |
| `results.json` | كل البيانات بصيغة JSON للمعالجة الآلية أو الإرسال للمراجعة. |

### حالات الـ signatures

- `OK_EXACT` — الـ pattern القديم لسه بيلاقي مكان واحد بالظبط في النسخة الجديدة. تمام، مفيش تعديل.
- `RELAXED_UNIQUE` — الـ pattern القديم ما بقاش يطابق، لكن بحث مُرخّى (يحافظ على opcode bits التعليمات
  ويمسح الـ registers/immediates المتغيّرة، ويموّه التعليمات الـ PC-relative بالكامل) لقى مكانًا واحدًا،
  واتولّد pattern جديد من البايتات هناك وتم التأكد إنه وحيد في الملف كله. ده اللي بيتكتب في `Signatures.updated.cpp`.
- `AMBIGUOUS_EXACT` / `RELAXED_AMBIGUOUS` / `RELAXED_GEN_AMBIGUOUS` — فيه أكتر من مكان محتمل.
  محتاج تحديد يدوي (IDA/Ghidra). الأداة ما بتخمنش.
- `MISSING` — مفيش أي match؛ الدالة غالبًا اتكتبت من جديد أو اتشالت.
- `EMPTY` — الـ pattern فاضي أصلًا في الريبو (حاليًا `RaknetUpdate` و `ItemInHandRenderOffhandItem`).

ملحوظات تقنية مهمة على الـ patterns المتولّدة:

- الـ runtime scanner في `Signatures.cpp` بيحتاج على الأقل **instruction word واحدة مثبّتة بالكامل**
  (4 بايتات حقيقية ورا بعض) كـ anchor، وطول الـ pattern لازم يكون مضاعف 4، وعلامة الـ wildcard هي `?` واحدة.
  الأداة بتضمن التلاتة دول في أي pattern متولّد.
- الـ signatures اللي ليها `adjustment` (حاليًا `NameTagThirdPersonPatch` بـ +16 و
  `ItemInHandFirstPersonTransformPatch` بـ +36) بتفضل محتفظة بنفس الـ adjustment.

## الـ Offsets — حدود الأتمتة

الـ offsets هي إزاحات حقول الـ structs جوه ملف **stripped**، ومفيش طريقة آلية موثوقة 100% لتحديدها
من غير رموز (symbols). عشان كده الأداة **لا تعدّل الهيدرز تلقائيًا**، لكنها بتطلّع دليلًا في `offsets_report.md`:

- `FOUND_IN_MAPPED_FUNCTION` — القيمة المتوقعة لسه مستخدمة كـ load/store offset جوه دالة مرتبطة بالـ struct ده
  (من الـ signatures اللي اتحلّت). دي أقوى علامة إن الـ offset لسه صح.
- `FOUND_GLOBALLY_ONLY` — القيمة موجودة في مكان ما في النص المُبرمج، لكن مش في الدوال المرتبطة. علامة ضعيفة.
- `NOT_FOUND` — القيمة مش ظاهرة خالص؛ عمود `neighbours` بيوريك الإزاحات القريبة (ضمن ±0x40)
  اللي ظهرت فعلًا في الدوال المرتبطة، ودي أقوى مرشّحات الـ offset المُزاح (مثلًا: متوقع `0x440` والـ functions
  بتستخدم `0x448` دلوقتي).

قبل ما تغيّر أي offset في الهيدرز، أكّد التغيير يدويًا في IDA/Ghidra عند نفس الدوال اللي الأداة ربطتها.

## بعد ما النتائج ترجع

1. راجع `Signatures.updated.cpp` (الـ diff مقابل الأصلي) وتأكد إن كل `RELAXED_UNIQUE` في مكانه الصح
   (مقارنة سريعة بالدالة في IDA/Ghidra للدوال الحساسة).
2. صفّي قسم **Manual queue** في `report.md` يدويًا، واكتب الـ patterns الناقصة بنفس أسلوب الريبو.
3. طبّق تعديلات الـ offsets اللي أكّدتها في `include/bettertools/sdk/offsets/*.hpp`.
4. حدّث إصدار اللعبة المدعوم: `Version.hpp` و`lip.toml` و`CHANGELOG.md` (النسخة الجديدة في `1.5.11` لسه
   ما اتحدّثتش لأن التحديث الفعلي بيتم بعد تشغيل النوت‑بوك ومراجعة النتائج).
5. ابنِ وابعت `libBetterTools.so` على جهاز حقيقي للتأكد إن `resolveAll()` بيلاقي كل حاجة من غير duplicates.

## لو معندكش لاب توب ولا IDA/Ghidra

عادي جدًا — كل البحث اليدوي بيتم جوه Colab نفسه من الموبايل، من غير أي برنامج تاني:

- شغّل النوت‑بوك كالعادة (هو بيشغّل الأداة مع `--manual-find` تلقائيًا).
- الأداة بتدوّر على الدوال الفاضية (مثل `RaknetUpdate` و`ItemInHandRenderOffhandItem`) بأربع طرق:
  أسماء الـ dynamic symbols (كلمات مميزة زي `raknet`/`rakpeer` وزنها عالي، وكلمة `update` العادية وزنها ضعيف)،
  مراجع النصوص اللي فيها كلمات مفتاحية (مثل `offhand` أو `RakNet`)،
  وتحليل الجوار — دوال قريبة من دوال مشابهة محسومة وبتستدعي نفس الدوال المساعدة (callees)،
  وفحص مين بينده المرشّح (BL callers) — خصوصًا لو دالة محسومة قريبة هي اللي بتندهه، ودي أقوى علامة إنه بداية دالة حقيقية.
- النتائج في قسم **`Manual finder candidates`** في `report.md`: مرشحون مرتبون بالأدلة،
  وأعلى مرشّح مكتوب معه الـ pattern الجاهز وdisassembly مختصر.
- وفيه ملف `manual_summary.md` صغير فيه نفس المرشحات مختصرة (أعلى 5 لكل دالة) + أفضل مرشّح لكل نوع دليل، عشان يتقري بسرعة.
- ابعت `report.md` و`results.json` زي ما هما، والمراجعة والتطبيق على الريبو بيتم من ناحيتي.

## استكشاف الأخطاء

- **«libminecraftpe.so غير موجود»**: النوت‑بوك مفتوح بحساب مختلف، أو الملف مش في My Drive.
  حدّد المسار يدويًا في خلية Drive (`SO_PATH_OVERRIDE`).
- **Exit code 2 من الأداة**: مفيش ولا signature واحدة اتلاقت — غالبًا الملف مش `libminecraftpe.so` بتاع
  أندرويد arm64، أو نسخة مختلفة جذريًا، أو الريبو المُحمّل قديم. شيّك على Build ID والـ version candidates في `report.md`.
- **`git clone` فشل في Colab**: النوت‑بوك بيحمّل `Signatures.cpp` والهيدرز من GitHub مباشرة كبديل،
  والأداة نفسها مضمّنة جوه النوت‑بوك، فالمفروض ما تحتاجش أي حاجة تانية.
- **النوت‑بوك قديم** بعد تعديلات على الأداة: شغّل محليًا
  `python3 scripts/build_colab_notebook.py` وارفعه على Drive من جديد.

## الاختبارات

```sh
python3 scripts/test_extract_signatures.py
```

الاختبارات بتبني ELF صغير مُصنّع يحاكي تغييرات نسخة جديدة (تغيّر registers/immediates،
وتغيّرات PC-relative، وduplicates) وبتتحقق من كل الحالات، إضافة إلى تحليل ملفات الريبو الحقيقية.

## نتيجة التحقق على الملف الحالي في Drive (2026-12-15)

تم تشغيل النوت‑بوك على `libminecraftpe.so` الحالي في Drive وكانت النتيجة:

- الحجم: 343,574,896 بايت — Build ID: `c49cfa3e05869104c8915406b8865945b9d9c8a7`
- الـ signatures: **228 من 228** الـ patterns غير الفاضية `OK_EXACT` (كل واحدة بتلاقي مكانًا وحيدًا)،
  و2 فاضيين (`RaknetUpdate` و`ItemInHandRenderOffhandItem`) لسه محتاجين pattern يدوي.
  يعني الملف ده هو نفس البناء اللي الـ patterns الحالية في `Signatures.cpp` معمولة له أصلًا —
  **مفيش أي تعديل مطلوب**، وبالتالي لم يُنتَج ملف `Signatures.updated.cpp`.
- الـ offsets (من 247 ثابت): 62 `FOUND_IN_MAPPED_FUNCTION`، و129 `FOUND_GLOBALLY_ONLY`، و**0 `NOT_FOUND`**،
  و56 `SKIPPED_NON_FIELD`. مفيش offset واحد اختفى من البناء ده، فالهيدرز الحالية سليمة كما هي.

لو نزلت نسخة لعبة أحدث فعلًا لاحقًا، شغّل نفس النوت‑بوك عليها: أي `RELAXED_UNIQUE` هيظهر في
`Signatures.updated.cpp` جاهز للمراجعة والدمج.

وفي أحدث تشغيل (نفس اليوم) ضاف الفلتر الجديد قائمة سلاسل بشكل نسخ Bedrock
(`1.21.80` و`1.21.90` و`1.21.110` و`1.21.120` و`1.16.100`) — دي أرقام نسخ مخططات محتوى
داخل بيانات اللعبة وليست رقم نسخة اللعبة نفسها بشكل قاطع، عشان كده الملف بيتم تتبعه
بالـ Build ID أعلاه لا برقم مستخرج من النصوص. نتيجة الـ signatures والـ offsets
ثابتة في كل التشغيلات: 228 ‏`OK_EXACT` وصفر `NOT_FOUND`.
