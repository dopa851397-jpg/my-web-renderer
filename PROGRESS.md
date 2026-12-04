# PROGRESS.md — سجل دورات العمل (سجل حي)

> كل دورة عمل تُسجَّل هنا: ما نُفّذ، ما اختُبر، النتائج، وما التالي.
> التفصيل التقني للمكونات في CODEGEN.md / COMPONENT_INVENTORY.md / MISSING_COMPONENTS.md.

---

## دورة 2026-12-03 (1) — استعادة وتشغيل سلسلة توليد WebIDL

### السياق
- الفحص الأولي للدورة: الشجرة تحتوي 71,762 ملفًا متتبعًا، بلا نظام بناء (إزالة مقصودة)،
  و1,656 ملف IDL لكن **toolchain التوليد محذوف بالكامل** (فئة `chromium_codegen` = 389 ملفًا
  في `docs/logs/removal_log.json`)، ولا `idl_parser` ولا mako/pyjson5/ply.
- التحقق: commit المصدر المثبّت `1de57fa19722fa6d6841d4f596c394d015580656` موجود في مرآة
  chromium/chromium على GitHub (API ‏200)، و`v8_revision = b601a234…` (tag ‏15.8.62.31) مطابق
  لقيد DEPS في `docs/provenance/chromium-158.0.8127.89.DEPS.txt`.

### ما نُفّذ
1. **أداة استعادة عامة** `tools/upstream/fetch_upstream.py`: تجلب من commit مثبّت، تتحقق من
   كل blob بـ git SHA-1 (content addressing)، تتجاهل ملفات بنية بناء Chromium، idempotent،
   تسجّل provenance manifests. scopes: `webidl_codegen.json`, `blink_missing_idls.json`.
2. **استعادة toolchain التوليد**: 631+14+7 = 652 ملفًا (bindings/scripts، build/scripts،
   mojo tools، v8 metagen، cmd_buffer script، tools/idl_parser، mako، pyjson5، ply)
   + استثناءات مقصودة (31 ملف BUILD.gn/OWNERS/…).
3. **تجريد بايتي dependencies**: `third_party/markupsafe` 3.0.4 و`third_party/jinja2` 3.1.6
   من PyPI مع تثبيت SHA256 (`docs/provenance/pypi_vendored.json`).
4. **اكتشاف وفقدان 591 IDL**: مقارنة القوائم الساكنة الرسمية (`idl_in_{core,modules}.gni`)
   مع الشجرة → 538 production + 53 for_testing مفقودة → استعيدت كلها متحققًا منها.
   القوائم حُوّلت إلى `tools/codegen/idl_lists/*.txt` (بيانات مثبّتة).
5. **خط الأنابيب** `tools/codegen/webidl_pipeline.py`: 4 مراحل مطابقة لاستدعاءات
   BUILD.gn الرسمية (collect ×4 + مولّدا IDL اختبار من json5، database، generate ×11 مهمة،
   validate). إصلاح مشكلتين: PYTHONPATH بسبب الرمز الرمزي `third_party/blink`،
   ومنع إضافة الـ IDLs المولدة إلى modules_for_testing.
6. **التحقق التشغيلي**:
   - `tools/idl_parser/run_tests.py` → **30/30 OK**.
   - collect → OK (2,235 IDL).
   - database → OK (14.3s).
   - generate → OK (330s) → **5,859 ملف C++** (2,928 .cc + 2,931 .h).
   - validate → OK («No new error»).

### ما لم يُنفذ في هذه الدورة
- دمج mojom/metagen/build_cmd_buffer generators في الخط (مستعادة، غير مدموجة).
- أي ترجمة/ربط C++ (لا يوجد نظام بناء بعد — MW).
- `check_generated_file_list.py` / `generate_event_interface_names.py`.

### المهمة التالية (محددة)
1. ~~نظام البناء MW~~ → **نُفّذ في الدورة التالية (أدناه)**.
2. دمج مولّدات mojom في خط أنابيب codegen بعد دراسة استدعاءاتها من BUILD.gn الرسمية.
3. تشغيل `generate_event_interface_names.py` و`check_generated_file_list.py`.

---

## دورة 2026-12-03 (2) — نواة نظام البناء MW (v0.1.0)

### ما نُفّذ
1. **`tools/mw/`** — نواة نظام البناء الموحد MW بلغة C++17 بدون أي تبعيات خارجية:
   - `src/json.{h,cpp}`: محلل/مُسلِّك JSON صارم + dump قانوني (مفاتيح مرتبة) للهاشنغ الحتمي.
   - `src/sha256.{h,cpp}`: SHA-256 (FIPS 180-4) — متجهات الاختبار الرسمية ناجحة.
   - `src/manifest.{h,cpp}`: نماذج `mw.json` + Module Registry.
   - `src/resolve.{h,cpp}`: محلل Precision Build — اختيار الوحدات من الميزات، إغلاق
     الاعتماديات الانتقالي، قواعد أمان الاستبعاد (لا استبعاد لإلزامية أو ليعتمد عليها
     مختار)، ترتيب طوبولوجي حتمي (Kahn + كسر التعادل بالمعرّف)، كشف الدورات.
   - `src/fingerprint.{h,cpp}`: Build Fingerprint حتمي (mw-fingerprint-v1).
   - `src/main.cpp`: CLI ‏`version | plan | fingerprint | doctor`.
   - `tests/test_mw.cpp`: **64/64 فحصًا ناجحًا** (`make test`).
   - `examples/module_registry.json` (13 وحدة تعكس RUNTIME_ARCHITECTURE.md) +
     `examples/minimal_app/mw.json`.
2. **`BUILD_SYSTEM.md`**: معمارية MW وسياسة الـ bootstrap وخارطة الطريق MW-2…MW-8.
3. **`tools/mw/README.md`**: التوثيق والقواعد الملزمة (نظام بناء واحد، C++ أولًا، حتمية).

### ما اختُبر فعليًا (Verified)
- `make test` → PASSED 64/64.
- `mw plan` على المثال: 9 وحدات مضمّنة مع الأسباب (بما فيها `graphics_engine` الاختيارية
  المضمّنة كاعتمادية إلزامية لـ rendering_engine)، 4 مستبعدة مع الأسباب، الترتيب الطوبولوجي
  صحيح، و8/8 ميزات محلوّة لمقدميها.
- `mw fingerprint` مرتين → نفس الـ SHA-256 ‏(e1269a6f…) = حتمية عبر التشغيل.
- `mw doctor --root ../..` → 18 فحصًا؛ الناقص فقط clang++/cl.exe (غير موجودين على مضيف
  تطوير Linux — متوقع).

### حدود هذا التسليم (بصدق)
- MW v0.1.0 = **تخطيط وبصمة وتدقيق** فقط؛ لا يترجم/يربط C++ بعد (MW-4 في Roadmap).
- الـ registry المبدئي بأسماء وحدات خشنة؛ المسارات الحقيقية تُربط في MW-6.
- الـ bootstrap: `tools/mw/Makefile` يبني ثنائي mw نفسه بـ g++ على المضيف؛ مسار MSVC/Windows في MW-4.

### المهمة التالية (محددة)
1. **MW-2**: دمج خط WebIDL codegen في MW كخطوة build (تشغيل `webidl_pipeline.py` +
   كاش content-hash + dependency tracking).
2. **MW-3**: دراسة استدعاءات مولّدات mojom من BUILD.gn الرسمية ودمجها.
3. **MW-4**: بدء ترجمة أول هدف C++ حقيقي عبر MW (هدف صغير قابل للقياس).
---

## دورة 2026-12-03 (3) — MW-2: توليد WebIDL تحت إدارة MW (v0.2.0) — منجز

### ما تم تنفيذه (Implemented)
1. **`tools/mw/src/filehash.{h,cpp}`**: هاشات محتوى للملفات/المجلدات/مجموعات
   الملفات/قوائم IDL (قانوني، حتمي، يستثني `__pycache__`/`*.pyc`) + كتابة ذرية.
2. **`tools/mw/src/cas.{h,cpp}`**: مخزن محتوى-عنواني محلي بأسلوب Bazel
   (`objects/<2hex>/<sha>`)؛ إزالة تكرار؛ `Materialize` يعيد كتابة الملف فقط إذا
   اختلفت المحتوى (0=تغيّر، 1=مطابق ولم يُمس، -1=خطأ).
3. **`tools/mw/src/process.{h,cpp}`**: مشغّل عمليات POSIX ‏(fork/execvp + pipes +
   poll + timeout→SIGKILL)؛ فرع Windows يعيد خطأ «غير مكتمل بعد» صريحًا (يكتمل مع MW-4).
4. **`tools/mw/src/codegen.{h,cpp}`**: محرك codegen كامل — سجل مولّدات معلني،
   ختم مدخلات لكل مولّد (قوائم IDL الكاملة + سكربتات + مجلدات أدوات + وسائط
   الإنتاج)، قاعدة حالة `.mw/state/codegen.json`، تخطٍ up-to-date مع تحقق
   من المخرجات المسجلة، build cache (inputs_hash→outputs) مع استعادة من CAS
   دون تشغيل سكربتات، كتابة في staging معزول ثم materialize إلى `gen/`، إزالة
   المخرجات الباتة، فحص فشل الاعتماديات (تلويث السلسلة)، ‏verify/clean.
5. **`tools/codegen/mw_codegen.json`**: سجل 9 مولدات يحاكي كلٌّ منها استدعاءً
   رسميًا واحدًا من `bindings/BUILD.gn` عند chromium@`1de57fa1…` حرفيًا
   (2 مولّدي IDL اختبار، 4 جامعي IDL، قاعدة web_idl، ‏generate_bindings
   ‏بـ 11 مهمة في استدعاء واحد مثبت، validate).
6. **CLI جديد**: ‏`mw codegen | codegen-plan | codegen-verify | codegen-clean`
   و`mw fingerprint --codegen-state` (مخطط v2 يدمج بصمة حالة التوليد).
7. **الاختبارات**: ‏`tests/test_mw.cpp` نما من 64 إلى **219 فحصًا** — تشمل
   خط أنابيب اصطناعيًا (9 سيناريوهات: بناء كامل، تخطٍ، تغيير ملف واحد يعيد
   بناء تبعياته فقط، استعادة cache بعد حذف مخرج، إزالة مخرج بات، عزل الفشل،
   round-trip للحالة، حتمية الهاشات عبر النسخ، مدخلات مفقودة) + ‏CAS + ‏process
   (timeout/env/exec-fail) + ‏filehash.

### ما اختُبر فعليًا على الخط الحقيقي (Verified)
- بناء كامل من `gen/` فارغ: **5m50s** → 5,856 ملف C++ (‏2,927 .cc + 2,929 .h)
  + 5 pickles + validate «No new error».
- إعادة تشغيل دون تغيير: **0.74s** — ‏9/9 مولدات up-to-date، صفر تشغيل.
- اختبار الاعتماديات (إضافة سطر إلى `attr.idl`): المولدات المستقلة الأربعة
  بقيت up-to-date؛ ‏collect_core→database→generate→validate أعيدت؛ **مخرج واحد
  فقط تغيّر بايتيًا (v8_attr.cc) و5,855 لم تُمس (mtime محفوظ)** — إثبات
  «المتأثر فقط يُعاد بناؤه».
- ‏revert للـ IDL: الاستعادة كاملة من build cache في **1.1s** (‏from_cache=true،
  صفر تشغيل سكربتات).
- ‏self-heal: التلاعب بملف مولّد → `mw codegen` يستعيده من CAS (generate فقط
  يتحرك) → `codegen-verify` نظيف.
- ‏fingerprint: v1 بلا تغيير (e1269a6f… — متوافق رجعيًا)، v2 مع الحالة حتمي
  (نفس القيمة عبر تشغيلين) وحساس (أي تغيير حالة يغيّره).
- ‏failed-state gating: حالة database الفاشلة (من تجربة صياغة IDL خاطئة) أجبرت
  على إعادة تشغيله دون المساء ما تغيّر — السلوك صحيح.

### حادثة بيئة وتم استردادها (بشفافية)
- اكتُشف أن `.git` المحلي أُعيد ضبطه إلى commit الأساس (‏28d1a809b) بينما
  الشجرة العاملة تحتفظ بكل العمل، و`gen/` فارغ. ‏`git ls-remote` أكد أن
  Remote سليم: الفرع عند `ac6cfb109` وPR #1 مفتوح.
- الاسترداد: ‏`git fetch` + `git reset ac6cfb109`‏ (fast-forward — لا إعادة
  كتابة تاريخ) + استعادة 171 ملفًا متتبعًا مفقودًا من القرص
  (‏`blink/renderer/build/scripts/`) + ملف mako تالف ترميزه من لقطة البيئة
  عبر `git checkout` (النسخة المثبتة في Git هي المرجع المتحقق).
- النتيجة: الرأس المحلي = remote تمامًا؛ التغييرات المتبقية = عمل MW-2 الجديد
  فقط. ‏`gen/` أُعيد بناؤه بالكامل عبر `mw codegen` نفسه (وهو ماثبت صحة MW-2
  من الصفر).

### حدود هذا التسليم (بصدق)
- ‏generate_bindings مولّد واحد (11 مهمة في استدعاء واحد): كل مهمة تقرأ نفس
  قاعدة web_idl، فتقسيمها 11 مهمة لا يضيف إصابات كاش دون قواعد بيانات
  مفصولة — التوثيق في ملاحظات السجل؛ يمكن إعادة النظر مع نسبة-الاختلاف (diff)
  لاحقًا.
- مشغّل العمليات POSIX فقط؛ ‏Windows (‏CreateProcess) مع MW-4.
- ‏`webidl_pipeline.py` لم يعد المسار الرسمي؛ تبقى كمرجع استدعاءات مستقل.

### المهمة التالية (حسب ترتيب الاعتماديات)
1. **MW-3**: دراسة استدعاءات mojom/metagen من `bindings/BUILD.gn` و
   `mojo/public/tools/BUILD.gn` الرسميين، استخراج وصف محايد للمدخلات/المخرجات
   وتسجيله في سجل MW (نقل منطق GN/Ninja ممنوع؛ حذف مولّد بلا إثبات ممنوع).
2. **MW-4**: backend ترجمة C++ داخل MW (اكتشاف المكنّات، response files،
   ‏.d dependency tracking، object cache، مكتبات ثابتة، ربط) — البدء بهدف
   C++ مستقل صغير وإنتاج مكتبة/تنفيذي حقيقي والتحقق منه.

## دورة 2026-12-03 (4) — MW-3: توليد mojom تحت إدارة MW (v0.3.0) — منجز

### ما تم (Implemented / Generated / Tested / Verified)

**دراسة upstream (قراءة فقط، خارج الشجرة):** سُحبت `mojom.gni` (81KB) و
`mojo/public/tools/bindings/BUILD.gn` ‏(عبر GitHub contents API عند
chromium@`1de57fa1…`؛ ‏`bindings/BUILD.gn` و`mojo/public/mojom/BUILD.gn`
غير موجودين في `chromium/chromium` — 404، المصدر الرسمي هو `mojom.gni`)،
وأُجريت سلسلة mojom الثلاثية يدويًا على كل ملفات `mojo/public/mojom/base`
الأربعين+واحد: ‏`precompile -g c++` → `cpp_templates.zip`، ثم
`mojom_parser.py` → 42 `-module`، ثم `generate -g c++` → المخرجات كاملة.

**المحرك (codegen.{h,cpp}) — قدرات جديدة مُختبرة:**
1. ‏`stage_copy`: إدخال يُنسخ من مسار في المستودع (أو مجلد `gen/` مولَّد
   سابقًا) إلى شجرة staging قبل التنفيذ — بديل محايد لدلالة `root_gen_dir`
   المشترك في GN (مخرجات الـ parser تغذي المولّدات). يُختم بالمحتوى كمدخل.
2. ‏`scan_exclude`: استبعاد مخرجات بلاحقة معينة من enumeration ‏(ملفات
   `-module` لا تُنشر من المولّدات).
3. ‏مولّدات **catalog-only** ‏(`enabled=false`): تُوصف وتظهر في `codegen-plan`
   بقرار `catalog` — لا تُنفَّذ أبدًا؛ أي مولّد موصول يعتمد عليها = خطأ تحميل.
4. دمج سجلات codegen متعددة: `mw codegen*` يحمّل `mw_codegen.json` +
   `mw_codegen_mojom.json` معًا (‏`--registry` قابل للتكرار للتجاوز)، مع
   تحقق تقاطعي (أسماء فريدة، ترتيب، الاعتماديات).
5. ‏`tool_dirs` في ختم المدخلات (توجيهات الأدوات كـ mojom/jinja2) — ختم
   محتوى-عنواني مع memoization.

**السجل (tools/codegen/mw_codegen_mojom.json):** سلسلة
`//mojo/public/mojom/base` موصولة (5 مولدات تحاكي استدعاءات `mojom.gni`
حرفيًا مع تكيفات محايدة موثقة في وصف السجل نفسه) + 7 مولدات catalog ‏(Java/
TS/JS precompile+generate، type_mappings) — لا حذف بلا إثبات.

**التشغيل الحقيقي (Verified):**
- ‏أول بناء مدمج: ‏14 مولّدًا، ‏`gen/mojo/` = 589 ملفًا (3.3MB)؛ إعادة تشغيل:
  14/14 up-to-date ‏~1s؛ ‏`outputs_sha256` ثابت عبر 3 تشغيلات.
- Probe تعليقات → السلسلة تعيد التشغيل لكن **صفر إعادة كتابة** (التعليقات
  لا تصل AST — CAS يمنع أي كتابة).
- Probe دلالي (struct جديد) → 9 إعادة كتابة فقط من 589 (ملفات wstring)؛
  message-ids كتب 0 (لا interfaces) — صحيح دلاليًا.
- Probe نحو غير صالح → parse فشل ⇒ **تلوث الاعتماديات**: ‏3 مولدات تالية
  رُفضت «dependency did not build» (نفس دلالة ninja).
- revert → `cache-hit` استعادة من CAS دون تشغيل سكربتات.
- ‏`make test`: **265/265** (‏+46 فحصًا جديدًا: ‏`TestCodegenStagedInputs`).
- ‏`codegen-verify`: 0 مشكلات مع المخرجات الجديدة كلها.

### حدود هذا التسليم (بصدق)
- الحبيبات لكل هدف base (أي تغيير في أي `.mojom` من الـ42 يعيد تشغيل
  المولدات الأربعة — لكن CAS يمنع إعادة الكتابة بايتيًا). تقسيم per-mojom
  ممكن لاحقًا بقوائم مولّدة ديناميكيًا.
- أهداف mojom الأخرى (1,158 ملفًا خارج base) لم تُوصَل — تُضاف عند حاجة
  ترجمة Blink الفعلية لمخرجاتها (MW-3b).
- ‏`--check-imports` معطّل (يستهلك build_metadata من GN فقط)؛ ‏`--scrambled_
  message_id_salt` و`--for_blink` و`--generate_message_ids` لهدف base كما
  في GN (message-ids مفعّل، التشفير بلا salt افتراضي).
- مشغّل العمليات POSIX فقط؛ Windows مع MW-4.

### المهمة التالية (حسب ترتيب الاعتماديات)
1. **MW-4**: backend ترجمة C++ داخل MW — البدء بهدف C++ مستقل صغير
   (ترجمة + ربط حقيقيان والتحقق من المكتبة/التنفيذ)، ‏response files،
   ‏.d dependency tracking، object cache. ثم أهداف صغيرة من الشجرة
   (‏`mojo/public/cpp` وbase أولًا — يستهلك مخرجات MW-3 مباشرة).
2. كشف سكربتات upstream التي تطبع أخطاء وتخرج 0 (قيد MW-2 المؤجل: لا
   ترقيع لسكربتات upstream — كشف من جهة MW عبر فحص السجلات/المخرجات).

## دورة 2026-12-03 (5) — MW-4: backend ترجمة C++ داخل MW (v0.4.0) — منجز

### ما تم (Implemented / Compiled / Linked / Tested / Verified)

**المحرك (‏`src/compile.{h,cpp}` — جديد، C++17 بلا تبعيات):**
1. اكتشاف المكنّات: ‏`$MW_CXX`‏ ثم cl.exe (Windows فقط، يتطلب بيئة
   Developer) ثم clang++ ثم g++ — الهوية (‏kind|binary|version) تدخل في
   كل الختمات؛ أي ترقية مكنّات تُبطل الختمات تلقائيًا.
2. مانيفست `mw-build-v1` ‏(`mw_build.json`): أهداف
   executable/static_library بمصادر وincludes وdefines وdeps ومعيار — مع
   تحقق كامل (مخطط، أسماء، أنواع، مصادر فارغة، ازدواج، اعتماديات مجهولة،
   دورات).
3. ختم لكل وحدة ترجمة: sha256(مصدر + أعلام + هوية مكنّات)؛ وتتبع رؤوس من
   ملفات `.d` التي يولدها المترجم نفسه (‏-MD) — ختم مجموعة الاعتماديات
   (محتوى كل رأس) + ختم قائمة الاعتماديات (يكتشف إضافة/حذف رأس).
4. كاش CAS ثلاثي: الأجسام، المخرجات (مكتبات/تنفيذيات)، **ومحتوى `.d`
   نفسه** (‏`dep_d_sha`) — مسح مساحة العمل أو `out/` يستعيد كل شيء من
   الكاش دون أي تشغيل مكنّات (بما فيه التحقق من الاعتماديات).
5. بناء تزايي per-TU: تغيير مصدر واحد ⇒ يُعاد ترجمة وحدته فقط؛ تغيير
   مكتبة⇒ إعادة ربط التابع دون إعادة ترجمة وحداته؛ تغيير ترويسة ⇒ كل
   الوحدات التي تشملها (عبر `.d`).
6. مكتبات ثابتة حتمية: ‏`ar rcsD` (أعضاء بوقت epoch صفر — أرشيفان من
   أجسام متطابقة متطابقان بايتيًا؛ مثبت قياسيًا) مع fallback ‏`rcs`.
7. استعادة من كاش البناء: مخرج مفقود أو معبث به + مدخلات متطابقة بايتيًا
   ⇒ materialize من CAS مع إعادة بت التنفيذيات (blobs عديمة النمط) —
   `ran:false` و«restored from cache (no toolchain run)».
8. حراسة اعتماديات + تشخيصات: هدف يعتمد على هدف فاشل = ‏`dependency did
   not build` (لا يُبنى ولا يُبلَّغ up-to-date)؛ تشخيصات المترجم الأصلية
   (GCC/clang/MSVC shapes) تُنقل كما هي في التقرير؛ الحالة الفاشلة
   مسجلة والتشغيل التالي إعادة محاولة تزايية.
9. CLI: ‏`mw build` / `mw build-plan` ‏(‏`--root --manifest --target --force
   --out --json-out --out-dir --mw-root --cas-root`).

**إصلاح جذري في `src/process.cpp` (اكتشاف هذا الدورة):** حل الانتظار القديم
كان ‏spin‏ كثيفًا (‏`poll`+`waitpid(WNOHANG)` بلا نوم، مع «elapsed» هوعداد
تكرارات زائف) — تحت cgroup بمعالجين افتراضيين حرم الأب الطفل من المعالج
(الدليل: ‏`/proc/<child>/stat` بحالة R وزمن CPU صفر)، فيظهر
`exit=-1` زائف ويُرفض كل مرشح مكنّات (أعراض: فشل يتبع المستهلك —
`| cat` ينجح و`| python3` يفشل). Heisenbug: أي syscall إضافي في الحلقة
(تسجيل/‏getenv/`system`) يمنح الطفل فرصة فيختفي العطل — لذلك كان التشخيص
بالملفات غير المشروطة و‏`/proc` فقط. الإصلاح: موعد monotonic
(‏`CLOCK_MONOTONIC`)، ‏`POLLIN|POLLHUP|POLLERR|POLLNVAL` ⇒ تصريف حتى
EOF، EOF ⇒ ‏`waitpid(WNOHANG)` + نوم 1ms (لا spin أبدًا)، المهلة ⇒
SIGKILL + حصاد حاجز. التحقق: 10/10 بناء عبر pipe، و‏8/8 في repro مستقل.

**الهدف المثبت (أول بناء حقيقي في المستودع):** ‏`mw_build.json` +
`examples/hello_mw/` — ‏`mw_demo_lib` (مكتبة ثابتة) + `mw_demo_app`
(تنفيذي): يُترجم ويُؤرشف ويُربط **ويُشغَّل** ويتحقق مخرجه
(‏"Hello, Ultra Desktop Framework (stamp: mw-4)" — الشطبة عبر
`MW_BUILD_STAMP` ‏define).

**الاختبارات (‏`make test` = 392/392، ‏+127 فحصًا في `TestBuildEngine`):**
مانيفست (6 فئات أخطاء)؛ خطة dry-run؛ بناء حقيقي في sandbox (توقيع الأرشيف
`!<arch>` + تشغيل التنفيذي ومطابقة المخرج)؛ مخطط الحالة + ختمات CAS؛
الحالة المستقرة؛ **الحتمية** (إعادة بناء قسرية ⇒ الهاشات متطابقة بايتيًا)؛
التزايي (مصدر واحد ⇒ وحدته فقط؛ مكتبة غير متأثرة لا يُعاد بناؤها؛ التطبيق
relink فقط)؛ تغيير ترويسة ⇒ كل المتضمنة؛ استعادة CAS (حذف `out/` +
مساحة العمل ⇒ صفر تشغيل مكنّات + التنفيذيات ما زالت تعمل + عودة الاستقرار
— ثبات `dep_d_sha`)؛ شفاء العبث؛ فشل + حارس + إعادة محاولة (الوحدة
المصلحة فقط؛ تغير بايتات الاعتمادية ⇒ إعادة ربط)؛ `--target`؛ حارس
«dependency not built»؛ round-trip للحالة عبر القرص.

**إثباتات التشغيل الحقيقي (P1–P11 على `examples/hello_mw`):** بناء كامل ⇒
مستقر ⇒ تغيير `main.cpp` (المكتبة تلمس، التطبيق يترجم وحدته) ⇒ تغيير
`greeter.cpp` (المكتبة تعيد الترجمة، التطبيق relink فقط ويطبع النص
الجديد) ⇒ تغيير ترويسة (كلتا الوحدتان) ⇒ revert ⇒ حذف `out/` (استعادة
CAS + بت التنفيذيات) ⇒ حذف `out/`+‏`.mw/build` (استعادة كاملة من CAS) ⇒
استقرار بعدها ⇒ عبث بالأرشيف (شفاء من CAS) ⇒ `--force` (إعادة بناء كاملة
وحتمية). كلها خضراء.

### حدود هذا التسليم (بصدق)
- **MSVC غير مُدّى بالتحقق**: أشكال الأوامر (response files،
  `/showIncludes`، lib.exe/link.exe) منفذة وفق المواثيق الموثقة، لكن لا
  نجاح يُدّعى قبل التشغيل الفعلي على Windows (قيد الميثاق).
- كاش CAS لمضيف واحد؛ لا كاش مشترك/بعيد بعد (MW-5).
- الترجمة متسلسلة داخل الهدف (لا jobserver/parallel بعد).
- حتمية `ar rcsD` مثبتة على GNU ar (Debian)؛ ‏llvm-ar/lib.exe غير
  متحقق بعد.
- أهداف المحرك الحقيقية (‏`mojo/public/cpp`، base، blink…) لم تُوصَل —
  هي MW-6؛ هذا التسليم يثبت Backend على هدف مستقل صغير كما يشترط المسار.

### المهمة التالية (حسب ترتيب الاعتماديات)
1. **MW-6**: graph ترجمة الوحدات من `examples/module_registry.json`
   الحقيقي — البدء بـ `mojo/public/cpp` + `base` (يستهلك مخرجات MW-3
   مباشرة): مسارات مصدر لكل وحدة، مكتبات ثابتة صغيرة، ثم التوسع.
2. كشف سكربتات upstream التي تطبع أخطاء وتخرج 0 من جهة MW (قيد MW-2
   المؤجل — لا ترقيع لسكربتات upstream).
3. **MW-3b**: أهداف mojom إضافية عند حاجة blink الفعلية.
4. نسخة Windows/MSVC: يجب تشغيلها على Windows قبل أي ادعاء نجاح.

## دورة 2026-12-03 (6) — MW-6a: buildflags تحت إدارة MW + حادثة البيئة الثانية — منجز (مع جدار موثق)

### ما تم (Implemented / Generated / Tested / Verified)

**حادثة البيئة الثانية (مفصحة — بلا إعادة كتابة تاريخ):** أعيد محلي
`.git` إلى commit الأساس (‏`28d1a809b`) ومسحت المخرجات غير المتعقبة
(‏`gen/`، ‏`.mw/`، ‏`.mw-cache/`، ‏`out/`، ثنائيات `tools/mw`) وحُذفت
171 ملفًا متعقبًا (شجرة `blink/renderer/build/scripts/` كاملة) واستُعيد
قالب mako التالف. `git ls-remote` أكد سلامة origin عند `61750a4a3`
(كل الالتزامات + PR #1 سليمة). الاستعادة: ‏`git fetch` +
`git reset origin/<branch>` + ‏`git checkout` للشجرة المعدودة (171 ملفًا
+ القالب) + إعادة تشغيل `fetch_upstream.py` (سكربت buildflags، blob-SHA
مطابق). **لم يُعدَّل أي تاريخ ولم يُفقد أي commit.** الدرس المطبق:
الدفع الفوري بعد كل مرحلة (تم — `61750a4a3` دُفع قبل الحادثة).

**MW-6a — بنية buildflags المولدة (الاعتمادية الأولى لترجمة base):**
1. **دراسة upstream (قراءة فقط):** سُحبت عند chromium`1de57fa1…`:
   `build/write_buildflag_header.py` (المولّد الرسمي — أُعيد للشجرة
   المسار الرسمي مع برهان blob-SHA `8eda285c…`)، وقوالب
   `buildflag_header.gni` / `pa_buildflag_header` (بنية تحتية — **لم تُنقل**)،
   وجداول القيم: `base/BUILD.gn` (15 هدف buildflag)،
   `partition_alloc.gni` + `src/partition_alloc/BUILD.gn` (62 علمًا).
   سكربت partition_alloc الخاص (`PA_BUILDFLAG_INTERNAL_*`) كان موجودًا
   أصلاً في الشجرة (نجو من التقليم) وتحققت منه البراهين.
2. **السجل المحايد** ‏(`tools/codegen/mw_buildflags.json`): 9 مولدات
   (debugging/fuzzing/tracing/sanitizer/cfi/clang_profiling/
   synchronization/protected_memory/partition_alloc) — كل واحد يستدعي
   السكربت الرسمي بملف استجابة (قيم الأعلام) + مسار رأس؛ يعمل عبر نفس
   محرك codegen (ختم/حالة/كاش/تزايي). ملفات القيم + **تعبير GN المصدر
   لكل قيمة** موثقة في `tools/codegen/buildflags/README.md` (تهيئة
   المضيف: x64/Linux/GCC/release).
3. **إصلاح سجل مكتشف بالاختبار:** أول إعادة تشغيل فشلت
   (‏`missing input file(s)`) لأن `resolve_list` يُختم كمسارات ملفات
   (صحيح لقوائم mojom/IDL، خاطئ لملف استجابة أعلام) — الإصلاح بياني
   بحت: الملف يُختم عبر `inputs.files` ويوصل عبر `@repo@`. الدرس:
   الاختبارات الحقيقية تكشف دلالات المحرك التي الاختبارات الاصطناعية
   تخفيها.
4. **إثبات إغلاق التضمين لأول TU حقيقي من base:**
   ‏`base/strings/string_number_conversions.cc` — بعد توليد رؤوس
   buildflags التسعة + مسار شامل واحد (‏`-Ibase/allocator/
   partition_allocator/src`)، **صفر ملفات مفقودة** (‏0 fatal errors).
   ما تبقى ليس نقص مصدر بل **جدار مكتبة C++23**: الشجرة تتطلب
   `std::from_range`/`std::ranges::fold_left` (مكتبة GCC≥13 أو
   clang+libc++) والمضيف فيه GCC 12.2 فقط (لا clang قابل للتنفيذ، لا
   وصول لمستودعات حزم) ⇒ **ترجمة base الفعلية على هذا المضيف معلقة
   بصدق** — MW جاهز والأداة ناقصة. المساران الأماميان: تشغيل MSVC على
   Windows (‏STL كامل، ‏/std:c++20+) أو توفير GCC≥13/clang.

**التشغيل الحقيقي بعد الحادثة (Verified):**
- إعادة بناء كاملة من الصفر (CAS ممسوح): ‏`mw codegen` ⇒ **ok، 23 مولّدًا،
  ‏6,462 ملفًا في `gen/`** (5,856 WebIDL + 589 mojom + 9 buildflags) —
  إثبات MW-2/3/6a من الصفر بعد ثانيتين حادثتين.
- إعادة تشغيل: 23/23 up-to-date (‏ran:0) — التزايي والحالة بعد الاستعادة.
- `make test`: **392/392** بعد الاستعادة.
- ‏`mw build`: ‏`examples/hello_mw` أعيد بناؤه من الصفر (مكتبة+تنفيذي)
  والتنفيذي طبع ختمه — MW-4 سليم بعد الحادثة.

### حدود هذا التسليم (بصدق)
- جدار C++23 (أدوات المضيف) — لا يمكن ترجمة أي TU حقيقي من
  Chromium 158 هنا؛ الإثباتات السابقة كلها على أهداف MW المستقلة أو على
  مستوى رأس/تحديد نحو (‏-fsyntax-only حتى جدار المكتبة).
- قيم buildflags: تهيئة مضيف موثقة؛ بعض القيم "host choice" حيث تكون
  افتراضيات GN في ملفات بنية تحتية غير مسحوبة — لا تؤثر على الصحة
  النحوية للترجمة (بوصلات وقت تشغيل) وهي أول مكان للنظر عند أي
  سلوك runtime غريب.
- سجلات MW-6 الكاملة (رسوم مصدر الوحدات من الـ registry) لم تُبنَ بعد.

### المهمة التالية (حسب ترتيب الاعتماديات)
1. **MW-6b**: تجهيز مسار ترجمة فعلي —إما أداة أحدث على المضيف
   (GCC≥13/clang — خارج شبكة السماح الحالية)، وإما Windows/MSVC (يجب
   التشغيل هناك قبل أي ادعاء)، وإلا الاستمرار بما يمكن إثباته هنا:
   `-fsyntax-only` للأهداف الصغيرة ذات الإغلاق النحوي المكتمل +
   توليد buildflags/codegen المتبقي.
2. كشف سكربتات upstream التي تطبع أخطاء وتخرج 0 من جهة MW (قيد مؤجل).
3. MW-3b: أهداف mojom إضافية عند حاجة blink الفعلية.

## دورة 2026-12-03 (7) — MW-6b: أول كود محرك حقيقي (V8) يُترجم ويُؤرشف ويُربط ويُشغَّل عبر MW — منجز

### ما تم (Compiled / Linked / Tested / Verified)

**الاختراق:** جدار C++23 كان خاصًا بـ Chromium base وليس بـ V8 — ‏V8 15.8
يتطلب C++20 فقط (يفرضه `v8config.h`) و‏GCC 12.2 على المضيف ينفذه. بعد
مسح ‏`v8/src/base`: **ثلاثة TUs حقيقية من محرك JavaScript تُترجم نحوًا
بشكل نظيف** (‏`bits.cc`، ‏`division-by-constant.cc`، ‏`abort-mode.cc`)؛
الباقي يتطلب تبعيات DEPS غير موجودة في الشجرة (‏gtest_prod.h لـ
file-utils، llvm-libc لـ ieee754، absl لـ bounded-page-allocator — مرشحة
للاستعادة البث-موثقة عند الحاجة).

**أهداف MW-6b في `mw_build.json` (المُنتِج الرسمي):**
1. ‏`v8_base` — مكتبة ثابتة من مصادر V8 الحقيقية (‏`v8/src/base/*.cc`،
   includes ‏`v8`، ‏`NDEBUG`، معيار **c++20 لكل هدف** — بينما أهداف
   hello_mw ‏c++17 في نفس المانيفست: المعيار لكل هدف مثبَت).
2. ‏`v8_base_probe` — تنفيذي (كودنا في `examples/v8_base_probe/`) يربط
   مع الكود الحقيقي ويتحقق من دلالته الموثقة:
   `SignedDiv32(17,5)=3`، ‏`SignedDiv64(-19,4)=-4`، ‏`SignedDiv32(7,0)=0`
   (حارس القسمة على صفر)، ‏`g_abort_mode` — **VERIFIED، exit 0**.

**التحقق (Verified):**
- ‏`libv8_base.a` ‏(17.7KB) فيها الأجسام الثلاثة ورموز V8 الحقيقية
  (‏`nm`: ‏`v8::base::bits::SignedDiv32`، ‏`MagicNumbersForDivision`…).
- ‏التزايي: تعديل `bits.cc` ⇒ إعادة ترجمة وحدته فقط (‏reused:2 للباقي)؛
  ولأن تعديل التعليق **لا يغير بايتات الكائن**، هاش الأرشيف لم يتغير
  ⇒ **لم يُعد ربط الـ probe إطلاقًا** (صحة سلوكية للنظام المعنون
  بالمحتوى — نفس الدرس من اختبار إعادة المحاولة). revert ⇒ استقرار كامل
  (‏4/4 ran:false) والتنفيذيان ما زالا يتحققان من مخرجهما.

### حدود هذا التسليم (بصدق)
- ثلاثة TUs من ‏`v8/src/base` فقط — ‏V8 الكامل يحتاج استعادة تبعيات DEPS
  (‏gtest/llvm-libc/absl/… بأدلة provenance كما في cycles 1-3) وgraph
  ترجمة الوحدات (MW-6b كمرحلة ممتدة).
- لا شيء هنا يمس Blink (جدار C++23 للمضيف ما زال قائمًا كما وثّق
  cycle 6) ولا WebAssembly/الوقت التشغيلي — التقدّم نحو "أول تطبيق
  HTML/CSS/JS" يمر عبر V8 أولًا (‏js_engine) ثم base/blink عند توفر
  أداة أحدث أو Windows/MSVC.

### المهمة التالية (حسب ترتيب الاعتماديات)
1. توسيع ‏`v8_base`: استعادة تبعيات DEPS الموثقة (googletest لـ
   gtest_prod.h، llvm-libc، abseil) من revisions المثبتة في DEPS الخاصة
   بـ V8 15.8 — ثم وحدات V8 أوسع (‏`src/base/platform`، ‏`src/strings`).
2. كشف سكربتات upstream التي تطبع أخطاء وتخرج 0 من جهة MW (قيد مؤجل).
3. Windows/MSVC: تشغيل فعلي قبل أي ادعاء.


---

## دورة 2026-12-03 (8) — MW-6c: توسيع V8 باعتماديات مُشتقة تجريبيًا (platform + strings + absl + simdutf + googletest) — منجز

### ما تم (Restored / Compiled / Archived / Linked / Run / Verified)

**أولًا — اشتقاق الاعتماديات الفعلية (لا النظرية):**
- مسح شامل لكل تضمينات TUs ‏`v8/src/base` (‏78 ملف .cc ‏في
  `v8/src/base/**`، منها 20 في `platform`) و`v8/src/strings` (‏7 TUs).
- تحقق تجريبي **وحدات-بحدات** بـ `g++ -fsyntax-only` بمجموعات تضمين مرشحة:
  ‏9/9 وحدات `platform` صارت نظيفة، و3/7 وحدات `strings` نظيفة.
- **استعيد googletest** ‏(`0b656495436f57212be8700794a3d5fb14000c5f` — نفس
  التثبيت في DEPS الخاصة بـ V8 وChromium) + ترويسات
  `testing/gtest/include` الوسيطة من Chromium ‏(`1de57fa1…`) عبر
  `tools/upstream/scopes/v8_deps.json` — ‏30 ملفًا، كلها blob-SHA verified
  (‏`docs/provenance/v8_deps_restore.json`). ‏`platform.h` في V8 يتضمّن
  `testing/gtest/include/gtest/gtest_prod.h` — هذا كان النقص الوحيد
  المتبقي لـ 5 وحدات platform.
- **اكتُشف أن abseil-cpp وhighway وsimdutf موجودة أصلًا** في الشجرة
  (استعادة الطور الأول الموثقة) وكانت كافية تجريبيًا — لم تُستعد مرة أخرى
  (لا ازدواجية مصادر).‏ `v8/include/cppgc` موجود — كان `-Iv8/include`
  ناقصًا فقط.
- **أُجِّل بصدق:** ‏`char-predicates.cc` (يتطلب ترويسات ICU —
  `third_party/icu` في الشجرة هيكل فارغ بلا ترويسات) و4 وحدات strings
  (‏`string-hasher`/`string-stream`/`string-builder`/`uri`) التي تحتاج
  مخرجات **metagen** الخاصة بـ V8 (‏`instance-types.h`،
  `bytecodes-builtins-list.h`) — MW لا يولد بعدُ مخرجات metagen.

**ثانيًا — إغلاق الربط مشتق تجريبيًا (nm/ld، ليس نسخة من GN):**
- ‏`v8::base::Mutex` ينفذ عبر `absl::Mutex` **خارج الخط** ⇒ لا بد من ترجمة
  `absl/synchronization/mutex.cc` نفسه. اشتُق الإغلاق بالتكرار: كل رمز
  `U absl::…` غير المحلول يقود إلى مصدره في الشجرة حتى الاستقرار:
  **38 TU** ‏(mutex + futex/per_thread_sem/kernel_timeout/waiter_base +
  spinlock/spinlock_wait/sysinfo/thread_identity/low_level_alloc/
  cycleclock/unscaledcycleclock/raw_logging + stacktrace/symbolize +
  demangle/demangle_rust/elf_mem_image/vdso_support/address_is_readable/
  decode_rust_punycode/utf8_for_code_point + duration/clock/time/civil_time
  + ‏10 ملفات cctz المدمجة). استُبعد `stdcpp_waiter` و`sem_waiter` بعد أن
  أثبت الربط أنهما غير مطلوبين — **الإغلاق الأدنى المُثبت بالربط**.
- `unicode.o` غير محلول عند `simdutf::validate_utf8` و
  `simdutf::to_well_formed_utf16` ⇒ مكتبة `simdutf` (TU واحد، مصدر 2.9MB،
  ~10s عند -O0). ‏`platform-posix.o`/`logging.o` تقود إلى
  `g_abort_mode`/`V8_Fatal`/`CallOnceImpl`/`RandomNumberGenerator` ⇒
  توسيع `v8_base` بثلاثة TUs إضافية.
- كل مجموعة تضمينات لكل هدف **اختبرت فعليًا** قبل كتابتها في
  `mw_build.json` (لا تضمينات زائدة، لا ناقصة).

**ثالثًا — الـ probe ‏(`examples/v8_platform_strings_probe`):**
- 27 فحصًا على رموز حقيقية عبر كل المكتبات: ‏`Mutex` (خيطان × 1000 زيادة،
  ‏2000) + ‏`TryLock` مثنوي + ‏`RecursiveMutex` متداخل +
  `ConditionVariable` (‏`Wait` مستيقظًا بـ `NotifyOne` من خيط آخر، و
  `WaitFor` ينتهي بوقت محدد) + ‏`Semaphore` + ‏`Time`/`TimeDelta`/
  `TimeTicks`/`ThreadTicks` + ‏`OS::GetCurrentThreadId`/`Stack::
  GetStackStart` + ‏`MemoryProtectionKey` (‏seccomp في الحاوية يرفض
  `pkey_alloc` — يُسجَّل كملحوظة لا كفشل) + `RandomNumberGenerator` +
  `FastAsciiConvert<ToLowercase>` (‏"HeLLo MW"→"hello mw") +
  `FastAsciiCasePrefixLength<ToUppercase>` + جداول `unibrow`
  (‏`WhiteSpace`/`Letter`/`Uppercase`/`ToLowercase::Convert` — صُحّحت
  التوقعات مقابل **حقيقة تجريبية** بمسح الجداول).
- **VERIFIED، exit 0** — و**MW نفسه شغّل الهدف** (‏`ran: true` في نتيجة
  البناء، ليس تشغيلًا يدويًا).

**رابعًا — تدقيق الأرشيفات (وجود `.a` ليس نجاحًا):**
- ‏`libsimdutf.a` (‏4.9MB، عضو واحد): ‏`simdutf::validate_utf8`/
  `to_well_formed_utf16` رموز T.
- ‏`libabsl_sync.a` (‏2.6MB، **38 عضوًا**): ‏28 رمز T ‏لـ `absl::Mutex`.
- ‏`libv8_base.a` (‏356KB، 6 أعضاء): ‏`g_abort_mode` (D)، ‏`V8_Fatal`،
  `CallOnceImpl`، `NextBytes`، `SignedDiv32`…
- ‏`libv8_platform.a` (‏432KB، 9 أعضاء): ‏`Mutex::Lock`،
  `OS::GetCurrentThreadId`، `ConditionVariable::Wait`، `Time::Now`،
  `MemoryProtectionKey::AllocateKey`…
- ‏`libv8_strings.a` (‏188KB، 3 أعضاء): ‏`unibrow::WhiteSpace::Is`،
  `ToLowercase::Convert`…
- **انحدار:** ‏`v8_base_probe` القديم ما زال VERIFIED بعد توسيع
  ‏`v8_base`.

**خامسًا — مصفوفة التزايي/الكاش/المفقود/التخريب (كلها مجراة فعليًا):**
1. تعديل `platform.cc` بتغيير/sh ⇒ إعادة ترجمة **وحدته فقط** (reused:8)؛
   لا شيء آخر تُرجم.
2. تعديل تعليق فقط ⇒ الكائن **متطابق بايتيًا** (وضع حتمي) ⇒ هاش الأرشيف
   لم يتغير ⇒ **لم يُعد ربط الـ probe** (صحة سلوكية).
3. تعديل مُغيّر للـ codegen (رمز جديد `Mw6cRelinkProbe`) ⇒ إعادة أرشفة ⇒
   **إعادة ربط الـ probe** (‏`ran: true`) والرمز الجديد ظاهر في `.a` —
   إثبات أن تغيّر أرشيف اعتمادية يعيد الربط (‏`inputs_hash` يشمل
   `output_sha` لكل اعتمادية).
4. `rm out/v8_platform/libv8_platform.a` ⇒ **استعادة من CAS بصفر إعادة
   ترجمة** (‏9 كائنات لم تُلمس).
5. حذف كائن عمل (‏`mutex.o`) مع وجود Blob ⇒ استعادة من CAS بلا مترجم.
6. حذف كائن عمل + Blob ⇒ إعادة ترجمة + **إعادة تدفق الـ Blob بهاش مطابق**
   (‏`07c383a0…`).
7. تخريب الأرشيف (إلحاق 8 بايت) ⇒ اكتُشف عبر `output_sha` ⇒ استعادة
   **للبايتات المضبوطة** (هاش مطابق لحالة ما بعد الاستعادة) والـ probe ما
   زال VERIFIED.
8. revert ⇒ استقرار كامل (كل الهدفات `compiled=[]`).

### حدود هذا التسليم (بصدق)
- ‏4 وحدات strings ما زالت خارج البناء: `char-predicates.cc` (ICU) و
  `string-hasher`/`string-stream`/`string-builder`/`uri` (metagen) —
  الأسباب والأدلة أعلاه؛ استعادة ICU (حجيمتها كبيرة) ودمج metagen في
  `mw codegen` قرارات دورة منفصلة.
- مسار MSVC/Windows لم يُتحقق منه (لا مضيف Windows) — المهمة 4 معلقة؛
  أشكال أوامر MSVC في MW منفذة وفق المواثيق لكن **لا ادعاء بناء**.
- هذا **ليس بعدُ JS runtime** (المهمة 5): ‏isolate/heap الخاصَّان بـ V8
  لم يُبنيا؛ ما ثبت هنا هو طبقتا platform/strings + الاعتماديات.

### المهمة التالية (حسب ترتيب الاعتماديات)
1. **المهمة 3 — تدقيق مخرجات توليد الكود:** لكل مولّد مستعاد (‏9
   buildflags + WebIDL + mojom): قائمة المخرجات المتوقعة، فحص الوجود،
   فحص عدم الفراغ حيث يلزم بيان، استخدام Validator حيث يتوفر، بصمات
   المدخلات+المخرجات، كشف المخرجات القديمة/الناقصة، واختبارات فشل/نقص
   المولّد — الخروج 0 وحده ليس كافيًا.
2. المهمة 4 (‏MSVC + CI) ثم المهمة 5 (‏JS runtime: metagen/codegen خاص
   بـ V8 ثم isolate).


---

## دورة 2026-12-03 (9) — MW-6d: تدقيق مخرجات توليد الكود — عقود مخرجات لكل مولّد (المهمة 3) — منجز

### ما تم (Audited / Enforced / Tested / Verified)
- **الاكتشاف المحرّك:** فحص المسار أظهر أن `EnumerateStagingOutputs` يتخطى
  **بصمت** الملفات المعلنة التي لم يُنتجها السكربت — أي أن exit 0 + مخرجات
  ناقصة كانا سيمرّان دون أي كشف. لا يوجد بعد أي فحص عدم-فراغ أو وسوم أو
  عدّاد أدنى في `Run`/`Verify`.
- **العقود (MW-6d):** حقل `contract` اختياري لكل مولّد في السجلات الثلاثة
  (‏`min_files`/`min_bytes`/`contains`/`magic_hex`/`expect`/`notes`) —
  ‏23 عقدًا مسجلًا (‏9 WebIDL + 5 mojom نشطة + 9 buildflags)، **كل وسم/أرضية
  مدقَّقة مقابل 100% من المخرجات المسجلة فعليًا** (وليس عينة): الوسوم
  ‏`DO NOT EDIT`+`generate_bindings.py` لـ 5856/5856 ملف ربط،
  ‏`do not edit` بحالة حرفية لـ 546/546×3، magic ‏`800495` (pickle proto-4)
  للـ pickles الخمسة، ‏`800595` (pickle proto-5 — эмبيريقي) لـ 42 وحدة
  parser، ‏`504b0304` لملف القوالب zip، و`BUILDFLAG_INTERNAL_`/
  `PA_BUILDFLAG_INTERNAL_` لترويسات buildflags التسع.
- **الإنفاذ المزدوج:** ‏`RunGenerator` يفحص المخرجات المرحَلة **قبل** CAS/حالة
  (المخالف = `failed` مع بنود مقروءة، ولا شيء يُلمس في `gen/`)، و
  `codegen-verify` يعيد الفحص على القرص (بنود + حقل `detail` جديد في
  المخرجات). العقد مستثنى من الهوية الدلالية ⇒ لا إعادة تشغيل عند تعديل عقد
  (أُثبت: 0 تشغيل بعد إضافة العقود).
- **حقن حقيقي على الشجرة:** بتر ملف ربط إلى 100B ⇒ verify أفاد `drift` +
  بند عدّ (‏5855/5856) ⇒ `mw codegen` استعاد **من الكاش في 1.3 ثانية**
  (بلا إعادة تشغيل الـ6 دقائق) ⇒ تطابق بايتي بـ `cmp` ⇒ verify نظيف.
- **الاختبارات:** ‏`TestCodegenContracts` (‏97 فحصًا جديدًا؛ **489/489**) —
  ستة أنماط فشل (نقص/فارغ/بلا وسم/magic خاطئ/hex غير صالح/expect ناقص)
  تُفشل رغم exit 0، مع إثبات عدم وصول شيء إلى `gen/` أو الحالة، واكتشاف
  العقود المُضافة لاحقًا، والحذف التلقائي للمخرجات القديمة بعد الإصلاح.
- **المدققون حيث يتوفرون:** ‏`validate_web_idl` (رسمي، داخل سلسلة WebIDL،
  ومخرجُه محل عقد)؛ ‏`write_buildflag_header.py` ذاتي التحقق؛ لا مدقق mojom
  مستقل مستعاد — موثق بصدق.

### حدود هذا التسليم (بصدق)
- العقود تحرس **ما يُنتج** لا **ما يجب أن يعنيه**: فحص الدلالة شبه-الآلي
  (مثل صحة كل راية buildflags مقابل GN) يبقى توثيق provenance في
  `tools/codegen/buildflags/README.md` — العقود تمنع الفراغ/الناقص/المتلف.
- مخرجات V8 metagen غير مغطاة (لا مولّد metagen في MW بعد) — المهمة 5.
- ‏7 مولدات mojom catalog تبقى "غير موصلة" كما هي (لا تشغيل، لا عقد).

### المهمة التالية (حسب ترتيب الاعتماديات)
1. **المهمة 4 — مسار Windows/MSVC:** متطلبات MSVC 2022 + Windows SDK، كشف
   TOOLCHAIN في MW، أعلام/تعريفات/مسارات تضمين/سلوك الرابط لكل هدف، فروق
   GCC-vs-MSVC، واختبارات CI قابلة للتشغيل على Windows — **بدون مضيف
   Windows: يُجهَّز المسار + اختبارات CI ولا يُدّى بأي بناء**.
2. **المهمة 5 — JS runtime:** metagen/codegen خاص بـ V8 في `mw codegen`،
   أهداف V8 بترتيب الاعتماديات، ثم برنامج يهيئ isolate ويشغّل JS حقيقيًا
   (تنفيذ، إرجاع قيمة، أخطاء، ذاكرة، إيقاف) — Blink ممنوع قبل إثباته.


---

## دورة 2026-12-03 (10) — MW-7: مسار Windows/MSVC ‏(المهمة 4) — مُجهَّز + CI (لم يُشغَّل على هذا المضيف)

### ما تم (Audited / Fixed / Prepared / CI-committed)
- **تدقيق مسار MSVC في MW وكشف خلل حرج:** ‏`/Tc` يفرض ترجمة C — كان سيمنع
  بناء أي TU ‏C++ على Windows إطلاقًا. أُصلح (اللغة من الامتداد).
- إصلاح اقتباس `/D` (الآن بتهريب `\"` المضمّنة) + كشف نسخة cl من الـ banner
  الفعلية بدل السلكية.
- **الـ probe أصبح متعدد المنصات:** كتلة MPK محروسة بـ
  `V8_HAS_PKU_SUPPORT` — أُعيد التحقق على Linux (VERIFIED، exit 0) عبر MW
  وحده (أعاد ترجمة/ربط/تشغيل الـ probe فقط).
- **`mw_build_windows.json`:** ‏platform-win32.cc بدل TUs ‏posix؛
  `_CRT_RAND_S` لـ v8_base (متطلب `rand_s` الموثق من Microsoft — ‏V8 لا
  يعرّفه في المصدر)؛ الباقي مطابق (simdutf/absl/strings تدعم MSVC).
- **`tools/mw/build_msvc.cmd`:** bootstrap ‏MSVC بنفس مصادر/معيار Makefile
  (‏C++17) — يبني mw.exe + mw_test.exe.
- **`.github/workflows/mw-ci.yml`:** وظيفة `windows-latest` (dev-cmd ←
  bootstrap ← اختبارات ← doctor ← بناء Windows ← probe VERIFIED + artifact)
  + وظيفة `ubuntu-latest` (انحدار على checkout نظيف: make test + mw build +
  probe).
- **الحالة بصدق: لا مضيف Windows — لا ادعاء بناء MSVC هنا.** ‏CI هي قناة
  الدليل؛ إن كان أحمر، السجل هو مدخل التكرار التالي.

### حدود هذا التسليم (بصدق)
- لا حقل `libs` في MW — يُضاف فقط إذا أظهر CI حاجة ربط حقيقية (مثل dbghelp).
- اختبارات MW على Windows = المجموعة المحمولة فقط (الاختبارات المقيدة بـ
  POSIX مستثناة بالتصميم `#ifndef _WIN32`).
- تحليل `/showIncludes` بالإنجليزية فقط (قيد موثق منذ MW-4).

### المهمة التالية (حسب ترتيب الاعتماديات)
1. **المهمة 5 — JS runtime** (المتبقية الوحيدة): metagen/codegen خاص بـ V8
   إلى `mw codegen`، أهداف V8 بترتيب الاعتماديات، ثم برنامج يهيئ isolate
   ويشغّل JS حقيقيًا (تنفيذ، إرجاع قيمة، أخطاء، ذاكرة، إيقاف) — Blink ممنوع
   قبل إثباته من داخل هذا المشروع.
2. مراقبة نتائج CI لمسار Windows والتكرار من الأدلة.


---

## دورة 2026-12-03 (11) — MW-8: سلسلة المولّدات الخاصة بـ V8 (المهمة 5 — الجزء 1) — مُنفَّذة + مُتحقَّق منها محليًا

### ما تم (Audited / Fixed / Implemented / Verified)
- **`v8_build_config` كهدف action في MW** — يعكس مجموعة الوسائط التي يولّدها
  GN ‏@3559‏ (‏61 وسيط key=value) عبر `dump_build_config.py` الرسمي، ثم يُتحقق
  من مخرجه. ‏MW نفسه ينفّذ الـ executable (نفس نمط probe).
- **`run_metagen` كهدف action:** ‏`v8/tools/metagen/metagen.py`‏ (استعادة الدورة 1)
  يجمع الآن ‏9 ملفات TU لـ instance-types في `gen/metagen/instance-types.h`
  و`layouts.json` ‏(394 صنفًا، منها `SortState` بحقول الـ 13 الحقن
  `TaggedMember<...>` عند الإزاحات 4..52). حقل التعريف: `--libclang-dir`
  (المسار المُجهَّز أدناه). المدخلات: الملفات التسعة + شجرة `v8/src/objects`
  + قاعدة الأوامر — قائمة ملفات GCS الـ69 ميجابايت مستبعدة عمدًا وموثقة في
  provenance‏ (أداة staging herself تُعاد من مصادرها المثبّتة).
- **`run_torque` كهدف action:** ‏`out/torque_executable/torque_executable`
  ‏(مُترجم/مُرتبط بـ MW بالكامل: torque_main + torque + v8_base + v8_platform
  + absl + simdutf) يشغَّل عبر `tools/mw/run_torque.py` على ‏250 ملف `.tq`
  ‏(نسخ حرفي من قائمة `torque_files` في `v8/BUILD.gn`) ⇒ 765 ملف مخرج تحت
  `gen/torque-generated`‏. السكربت الغلاف يُنشئ مجلدات الإخراج الفرعية تمامًا
  كما يفعل ninja‏ (‏`ReplaceFileContentsIfDifferent` في `v8/src/torque/utils.cc`
  لا يُنشئها — كان هذا سبب الفشل الصامت الأول).
- **إصلاح محرك MW (ninja-equivalent):** أهداف action تُنشئ الآن المجلدات
  الأبوية لمخرجاتها المعلنة قبل التنفيذ (‏`dump_build_config.py` يفتح مخرجه
  بلا mkdir — كان يعتمد على ninja).
- **إصلاح حاسم في Makefile:** قائمة `-MMD -MP`‏ — التبعيات اليدوية لـ `main.o`
  كانت قديمة عبر تغيير تخطيط `BuildTarget`، فأنتجت binary مربوطًا يخالف ODR
  ينهار بـ SIGSEGV ‏(شُخّص خطأً في البداية كتسابق `shared_ptr` في slots —
  الاسترجاع يثبت أن الكود الأصلي سليم والشرح في التعليقات الآن دقيق).
- **مسار libclang لـ metagen‏:** لا يمكن الوصول إلى GCS ‏(`clang.rust-lang.dev`)
  من شبكة هذا المشروع؛ البديل الموثق: `tools/upstream/stage_llvm_libclang.py`
  يجهّز ‏`tools/upstream/llvm-libclang` ‏(gitignored) من وعاء PyPI المثبّت
  `libclang==18.1.1` ‏(bindings + `libclang.so`‏ — sha256 متطابق مع ما استُخدم
  فعليًا) + رأس clang المثبّتة `llvmorg-18.1.1` عبر GitHub API.
  ‏`cindex.py` يحمل shim توافق معاد التطبيق idempotently
  ‏(`Type.get_bases` عبر `CXX_BASE_SPECIFIER`‏؛ `Cursor.__eq__` آمن مع None) —
  libclang 18.1.1 lacks `clang_visitCXXBaseClasses` entirely, so the shim is
  load-bearing. Provenance: `docs/provenance/llvm_libclang_staging.json`.
- **استعادة مفقود:** ‏`v8/test/torque/test-torque.tq` من الـ commit المثبّت
  (قائمة الـ250 تحتاجه) — scope ‏`v8_torque_test_input.json`.
- **CI:** خطوة staging ‏(idempotent، قبل `mw build`) في وظيفة Linux.

### التحقق (على هذا المضيف)
- بناء بارد بعد `rm -rf gen`‏: ‏`mw build --manifest mw_build.json --jobs 4`
  ⇒ rc=0، ثلاثة أهداف ran ‏(config + metagen + torque)؛ ‏metagen ~40s و
  torque ~70s على نواتين.
- **المخرجات مطابقة بايتيًا** لنسختي العمل اليدويتين السابقتين
  (‏`diff -r` نظيف لـ `gen/metagen` و`gen/torque-generated`).
- بناء دافئ تالٍ: ran=0 (كل شيء up-to-date) — الحتمية والمصادقة كما في
  بقية أهداف MW.
- `make -C tools/mw test` ⇒ **605/605**.
- ‏`diff gen/v8_build_config.json` بعد إعادة التوليد: ثابت.

### حدود هذا التسليم (بصدق)
- هذا الجزء يُثبت **سلسلة المولّدات فقط**: instance-types.h/layouts.json/
  765 ملف torque تحت `gen/`. لا شيء من هذه المخرجات مُترجم أو مرتبط داخل
  libv8 بعد — ترجمة أهداف V8 (‏`v8_base` الواسعة) هي الخطوة التالية.
- ‏`mw_build_windows.json` لا يتضمن أهداف المولّدات بعد (CI-windows يبني
  مجموعة الأهداف الحالية؛ إضافة المولّدات لمسار Windows تتطلب خطوة staging
  مماثلة هناك — مقصودة، تُضاف مع خطوة ترجمة V8 على Windows).
- auth ‏GitHub انقطع عند النهاية (‏401) — دفع `d2b05009c` تم قبله بنجاح؛
  نتيجة CI للـ commit السابق (‏`3195b11e4`) لم تُفحص.

### المهمة التالية (حسب ترتيب الاعتماديات)
1. ترجمة أهداف V8 الواسعة في MW ‏(v8_base من مصادرك + `gen/torque-generated`
   + `gen/metagen`) ثم mksnapshot ثم embedded blob ثم isolate probe حقيقي —
   بترتيب الاعتماديات، وكل خطوة بـ MW وحده.
2. فحص نتيجة CI لمسار Windows (يحتاج auth) والتكرار من الأدلة.

## دورة 2026-12-03 (12) — MW-9: جذر مسار Windows + مخ Process الخاص بـ Windows + تهيئة واحدة لكل المستهلِكات + تدقيق عقود mojom + اختبار دخان TU المحرك — مُنفَّذة + مُتحقَّق منها

### ما تم (Root-caused / Implemented / Audited / Verified)

**1. جذر فشل Windows (مُشخَّص بالكامل من قناة التعليقات التوضيحية):**
- سجل التمهيد الكامل فُكّ ترميزه من قاعدة `gh api .../check-runs/<id>/annotations`
  (سجل المهام نفسه غير قابل للوصول من Sandbox): ‏`include\thread(79): error C2039:
  '_beginthreadex'` عند ترجمة `src/compile.cpp` ‏(خيط `std::vector<std::thread>`).
- التحقق من مصدر STL نفسه ‏(microsoft/STL ‏`stl/inc/thread`): السطر 10‏
  `#include <process.h>` والسطر 79 يستدعي `_beginthreadex` — و`build_msvc.cmd`
  يمرر `/Isrc`، وMSVC يبحث في مسارات `/I` **قبل** مسار النظام: أي أن
  `src/process.h` الخاص بـ MW كان يظلّل `<process.h>` الخاص بـ‏
  ‏لـ CRT. موجود منذ خيط MW-8 — ولهذا لم يخن Windows أبدًا.
- الإصلاح:‏ `git mv` إلى `src/platform_process.h` ‏(الحارس + 4 مستورِدين؛
  الترويسة توثق سبب منع الاسم القديم) — ‏commit ‏`36caefcd9`.
- **الدليل:**‏ run ‏`47193311479`: خطوة «Bootstrap mw.exe + mw_test.exe with
  MSVC» **ناجحة** + ‏70/70 اختبارًا المحمول **ناجحة** على windows-latest.
  كما أُصلح قصور `bootstrap_exit=` الفارغ: النجاح يُقرَّر الآن بوجود
  المخرجات (if أحادي السطر فقط — درس MW-8).

**2. مخ Process الخاص بـ Windows ‏(CreateProcessW) ‏— commit ‏`426a1b269`:**
- بعد نجاح التمهيد سقطت الخطوة التالية («Build Windows V8 targets») لأن
  `RunProcess` كان لا يزال دعامة `kNotImplemented` — وهذا هو سبب أن مسار
  MW على Windows لم يبنِ أي هدف من قبل.
- التنفيذ يعكس دلالات مسار POSIX: أنبوب واحد يدمج stdout+stderr ‏
  (‏compile.cpp يحلل ملاحظات `/showIncludes` من `output` لبناء `.d`)،
  خيط قارئ لتفريغ حجب مع حل انتظار نبضي 20ms بمهلة رتيبة،
  `TerminateProcess` + كائن مهمة `KILL_ON_JOB_CLOSE`، إغلاق مقبض المهمة
  **قبل join (ليضمن EOF ولا يعلق Join مع أحفاد)، بيئة موروثة + تجاوزات
  غير حساسة لحالة الأحرف بنهاية مزدوجة NUL، واقتباس argv وفق قواعد
  CommandLineToArgvW.
- خللان التقطتهما المراجعة قبل commit: ‏`lpEnvironment` كان `nullptr`
  حرفيًا‏(التجاوزات تُهمل بصمت)، وترتيب إغلاق المهمة/القارئ.
- لا يمكن تجميع هذا الفرع محليًا (لا MSVC في الـ Sandbox) — القاعدة
  المعتمدة: CI هو دليل MSVC، والخطوة التالية ستقيسه عبر قناة التعليقات.

**3. توسيع قناة أدلة CI ‏— commit ‏`ab2a3c420`:**
- خطوة بناء أهداف V8 على Windows تحفظ السجل في `v8_build_log.txt` وتطبعه،
  والنجاح يُقرَّر بوجود مخرجات (‏demo app/lib ‏+ probe.exe‏ — مع ملاحظة أن
  المكتبات الساكنة على MSVC تُسمّى `lib<prefix>.lib`).
- خطوة التشخيص صارت تعمل عند **أي** فشل وتفضّل سجل بناء V8، والسجلات
  الضخمة ترسل الرأس (قطعة) + الذيل (5 قطع) — أخطاء المترجم في الذيل —
  ضمن سقف 10 تعليقات لكل خطوة المقاس.

**4. تهيئة واحدة لكل المستهلِكات (جذران متتاليان):**
- **جذر أول ‏(torque):** شروط `@if(...)` في ملفات `.tq` تُقيَّم ضد
  `BuildFlags` **المضمَّنة في ثنائي torque وقت ترجمته**
  ‏(`v8/src/torque/torque-parser.cc:39-95`) — لا وسيط وقت تشغيل.
  جدول مقارنة راية-براية ضد وسوم المحرك الـ53 ‏(`v8_engine_config.json`)
  أعطى ثلاثة تعارضات بالضبط:‏ `V8_ENABLE_CONTINUATION_PRESERVED_EMBEDDER_DATA`
  (المحرك:صح، torque:خطأ — أضِف)، `V8_ENABLE_UNDEFINED_DOUBLE` (نفس الشيء
  — أضِف)، `V8_INTL_SUPPORT` (المحرك:خطأ وفق الانحراف المسجّل i18n=false،
  torque:صح — أزِل). الدليل الحي:‏ `maglev-graph-builder.h:927` فشل في
  البحث عن `Builtin::kGetContinuationPreservedEmbedderData` لأن
  `promise-misc.tq:462` يبوّبها بـ `@if`. ‏commit ‏`480701631`.
- **جذر ثانٍ (metagen):** الإصلاح كشف فشل فحص التخطيط ‏(exit 250):
  «Microtask:‏ .tq declares 1 field(s), C++ 0» — لأن
  `tools/mw/metagen_compile_commands.json` كان لا يزال بمجموعة الوسوم
  التسعة القديمة، فاستُخرجت تخطيطات C++ بتهيئة مختلفة عن `.tq`.
  أُعيد توليد أمر الحصاد من `v8_engine_config.json` ‏(نفس 53 وسامًا و11
  تضمينًا) — ‏commit ‏`932719e22`. الآن metagen ‏(تخطيطات C++) وtorque
  (‏`@if` + فحص التخطيط) وTUs المحرك كلها تُحلّ من **تهيئة واحدة**.
- **التحقق:**‏ `run_metagen` + `run_torque` أعيد تشغيلهما أخضران؛
  `layouts.json` يحتوي الآن `Microtask.continuation_preserved_embedder_data_`
  (إزاحة 4، حجم 8 — مطابق لـ Torque؛ 379 صنفًا)؛ البناء الدافئ يعيد
  تشغيل **صفر** أهداف (الاضطراب السابق «يُعاد تشغيله كل بناء» كان هذا
  الـ action يفشل ويُعاد). ‏الملف المولّد builtin-definitions.h بقي عضوين جديدين،
  والفرق المُطبَّع مقابل النسخة المخزونة `src/gen/intl-wasm` يُظهر فقط
  مدخلات `JSToWasmInterpreter*` التي تفوق عليها مولّدنا (النسخة المخزونة
  أقدم من `.tq` الحالية).

**5. تدقيق أرضية عقود mojom ‏(546) ‏— إعادة قياس لا خفض صامت — commit ‏`a4ae6baa1`:**
- السبب الجذري: ‏546 = 78 mojom × 7 (حساب مولّد shared على الشجرة الكاملة قبل
  الاقتطاع) — نُسِخ إلى العقود الثلاثة. الشجرة المقطوعة فيها 42 ‏.mojom
  فقط تحت `mojo/public/mojom/base` (معدودة على القرص).
- القياس الطازج (بعد إعادة تجسيد الاعتماديات التي يتيّمها `rm -rf gen`)
  يطابق ملاحظات كل مولّد حرفيًا:‏ message_ids ‏42 = 42×1‏، shared ‏294 =
  42×7‏، base_cpp ‏210 = 42×5. العقود تحمل الأرضيات المقاسة + ملاحظة
  تدقيق (تاريخ/طريقة/حساب)، وبنود «do not edit» و`min_bytes` أُعيد
  إنفاذها **حيًا**: 546 ربطًا بحامل الختم في 100% من المخرجات.
  `codegen-verify`:‏ ok=True، صفر مشاكل، 589 ملفًا تحت `gen/mojo`.
- إثبات إضافي لأداء آلية عقود MW-6d: تشغيلات exit-0 بعدد مخرجات خاطئ
  **رُفضت** قبل CAS/الحالة («produced 294 output(s); contract requires
  >= 546») ولم يمس شيء `gen/`.

**6. اختبار دخان TU المحرك تحت zig/clang — 11/11:**
- **قيد بيئة مسجّل:** GCC 12.2 في الـ Sandbox **لا يستطيع** تجميع TUs
  الثقيلة لهذا التثبيت من V8: ‏`flags.h:47` (‏`= default` مقارنة
  `Flags<..., std::atomic<uint8_t>>` من `isolate-data.h:331`) يستدعي
  تحويلًا constexpr غير constexpr في libstdc++ 12 (أُصلح في 13)، وكذلك
  `v8-wasm.h:67` (‏`unique_ptr::get`) و`instance-type-inl.h:236`،بالإضافة إلى
  «changes meaning of HeapGrowingMode» ‏(تشخيص خاص بـ GCC في `heap.h:281`).
  لذلك لا يمكن تخفيض وسوم المحرك لتفاديها — التثبيت يتطلب مكتبة
  قياسية أحدث، وهذا قيد أداة لا خطأ في الاستخراج.
- **المسار:** ‏`pip install ziglang==0.17.1` ‏(PyPI — المضيف المسموح) =
  clang من جيل 18 + libc++ 22.1.8 ‏(‏`std::atomic_ref` يعمل). V8 محرك
  Chromium ‏→ libc++ مسار مُثبت علويًا.
- **النتيجة:** 11/11 TU ثقيلًا تحت التهيئة الكاملة (53 وسامًا +
  المخرجات المولدة): contexts، interpreter، sandbox، objects، cpp-heap،
  wasm-engine، macro-assembler-x64، **maglev-graph-builder** (كائن 53MB —
  بعد إصلاح torque)، mark-compact (27MB)، isolate، module-compiler.
  صفر إخفاقات. ملاحظتان أداتيتان: يلزم `TMPDIR=/tmp` (خلل rename في
  ذاكرة zig) و`-c -o` صريح (مسار ذاكرة `-fsyntax-only` معطوب).
- هذا **ليس** بعد موصولة بـ MW: خط MW على Linux ما زال يبني المجموعة
  البدئية (6 TUs) بـ GCC — ربط أداة zig بـ MW (ملف غلاف `MW_CXX`)
  هو الخطوة التالية الطبيعية.

### ما تم التحقق منه (أرقام)
- محليًا: بناء كامل `mw_build.json` ‏rc=0 ‏(17 هدفًا)، دافئ = صفر تشغيل،
  اختبارات MW ‏605/605، دخان zig ‏11/11، ‏`codegen-verify` نظيف.
- CI ‏run ‏`47193311479` ‏(on ‏`426a1b269`): Linux ✓، Windows: التمهيد ✓ +
  70/70 ✓، خطوة بناء V8 = الفشل التالي (بلا قناة سجل بعد — أُضيفت في
  `ab2a3c420` وتُقاس في الـ run التالي).
- سلسلة الـ commits: ‏`36caefcd9` → `c8332c8d2` → `426a1b269` → `480701631` →
  `a4ae6baa1` → `ab2a3c420` → `932719e22`.

### المهمة التالية (حسب ترتيب الاعتماديات)
1. run CI التالي: دليل خطوة «Build Windows V8 targets» عبر قناة التعليقات
   الجديدة (أول قياس حقيقي لمخ Process على MSVC) والتكرار من الأدلة.
2. ربط مسار zig بـ MW ‏(غلاف `MW_CXX` ‏= `python3 -m ziglang c++`) وبناء
   `v8_base` الكامل ‏(564 مصدرًا من `v8_engine_config.json`) تحت MW وحده.
3. سلسلة mksnapshot ‏(المولّد الثالث — ما زال ahead) ثم الـ embedded blob.

## دورة 2026-12-04 (13) — MW-9 تكملة: مسار Windows/MSVC يعمل فعليًا — أول CI أخضر على المنصتين معًا

### ما تم (Root-caused / Fixed / Verified)
سلسلة الجذور مقيسة واحدة تلو الأخرى عبر قناة التعليقات (annotations) —
كل إصلاح بُني على دليل run فعلي، لا على تخمين:

1. **err 87 على CreateProcessW** (run ‏`47313895845`): ‏`process.cpp`
   صار يمرر `lpEnvironment=NULL` عندما لا توجد تجاوزات (المحرك لا يضبط
   `.env` أبدًا — الفحص أكده)، ومعالجة فاشلة صاخبة لـ stdin‏، وإعادة
   واحدة بلا `CREATE_NO_WINDOW`، وسياق المعاملات في نص الخطأ
   (‏`500cc3350`). النتيجة: ‏toolchain‏ = ‏`msvc|cl.exe|19.52.37029`.
2. **C1189 «C++20 or later required»** ‏(‏`v8config.h:12`): MSVC يعلن
   `__cplusplus=199711L` إلا مع `/Zc:__cplusplus` — أُضيف لملف الاستجابة
   (‏`d17a185ec`). ‏
3. **بوابة `_WIN32_WINNT`** ‏(`win32-headers.h:37`): ‏`_WIN32_WINNT=0x0A00`
   في كل أهداف المانيفست (‏`90f1a9300`).
4. **شلال `__builtin_expect` ‏(C3861)**: ‏cl.exe في وضع clang-cl يكذب عبر
   `__has_builtin`/`__has_attribute`/`__has_feature`. طبقات الإصلاح:
   تصفير `V8_HAS_BUILTIN_*` تحت `V8_CC_MSVC` في `v8config.h`
   (‏`beef536ed`)، حواجز `_MSC_VER` على مواضع اختيارات abseil‏
   (‏`7a7d8d1eb`+`807b6c709`)، فرع الهوية لـ `_likely_/_unlikely_` في
   rapidhash (‏`a5ad24199`)، ‏`ABSL_HAVE_ATTRIBUTE=0` + حواجز
   annotalysis/TSAN/MSan (‏`dc74669b9`+`ecca2f6c7`)، وتسمية
   `SynchLocksHeld::HeldLock` (‏`32a7db465`).
5. **الجذر الحقيقي لشلال mutex.cc — ‏C2589 ‏`(illegal token on right side
   of '::')` عند السطر 174**: ‏ماكروا `min/max` من `<windows.h>` يفسدان
   `std::min/std::max`. خطوة pwsh‏ الجديدة «أول 9 أخطاء»‏ (‏`4b9c09f28`)
   كشفتها بعد أن كان تقرير MW يبتُت رأس التشخيص — و`NOMINMAX` في كل
   الأهداف حلّها (‏`14121e11f`). كل الشلالات السابقة (C2039/C2065/…) كانت
   أعراضًا لهذا التفكك النحوي.
6. **‏C2664 ‏`GetModuleHandleA(L"...")`**: غيابه `UNICODE/_UNICODE` —
   طابقا مجموعة تعريفات Chromium Windows (‏`654b51e5d`).
7. **ربط المسبار**: 3 رموز غير محلولة — ‏`winmm.lib`‏ عبر دعم `libs`
   الجديد لمسار MSVC في `ArchiveOrLink` (‏`5bad2cfdd`)، ‏`cpu.cc`+
   `cpu-x86.cc` إلى `v8_platform`، و`int128.cc` إلى `absl_sync`.
8. **تشغيل المسبار**: 28/29 فحصًا نجحت؛ الوحيد `ThreadTicks::Now` —
   معايرة TSC في V8 على Windows‏ ترجع صفرًا في الاستدعاء الأول
   (‏`time.cc:844`)، و`WaitUntilInitialized()`‏ مصممة لهذا (لا شيء على
   POSIX) — أُضيفت للمسبار (‏`c6bcc39a3`).
9. **فخ CI نفسه**: خطاف‏ `bash -eo pipefail` في خطوة GitHub قتل
   أنبوب التعليقات عند `grep FAILED`‏ الناجح (عدم التطابق = خروج 1) —
   الحمايات أُضيفت (‏`35321e014`).

### البنية التشخيصية المنجزة (باقية للاستعمال)
- قناة التعليقات بسقف 10 لكل خطوة، وتقطيع b64‏ رأس+ذيل للسجلات الكبيرة.
- ‏`mw_probe_log.txt` مخصص + خطوة pwsh‏ ‏`MUTEXCC` لأول 9 أخطاء (canary
  دائم لـ mutex.cc).
- بروتو provenance‏ بأ.hash‏ certutil‏ — حسمت الشك بـ «استنساخ قديم»:
  الاختلاف كان CRLF مقابل LF فقط (العلامات في أسطرهما الصحيحة).
- أنبوب `PROBE|` (خروج + أسطر FAILED + الذيل) لقناة تشغيل المسبار.

### ما تم التحقق منه (أرقام)
- **run ‏`47342265739` ‏(on ‏`35321e014`): Linux ✓ + Windows ✓ — أول
  تشغيل أخضر كامل على المنصتين معًا.**
- خطوة Windows: تمهيد MSVC‏ ✓، ‏70/70 اختبارات ✓، كل الأهداف التسعة
  تجميع+ربط ✓ (‏absl_sync‏ = 41 مصدرًا/30.7ث، ‏v8_platform‏ = 9)،
  المسبار طبع ‏`VERIFIED: v8_platform + v8_strings probe: all checks
  passed` بخروج 0 ‏(run ‏`47341437645` أثبت الخروج 0 قبل إصلاح pipefail).
- محليًا: ‏605/605 اختبارات MW، ومسبار Linux ما زال يطبع VERIFIED بعد
  إصلاح ThreadTicks (الاستدعاء no-op هناك).
- سلسلة الـ commits: ‏`33177a6d9` → ‏`500cc3350` → ‏`d17a185ec` →
  `90f1a9300` → ‏`beef536ed` → ‏`7a7d8d1eb` → ‏`807b6c709` →
  `a5ad24199` → ‏`dc74669b9` → ‏`32a7db465` → ‏`ecca2f6c7` →
  `346dd1b7d` → ‏`cdbb37a72` → ‏`c66fe5620` → ‏`60c4dcdb8` →
  `0a2afba7c` → ‏`d15c9af65` → ‏`4b9c09f28` → ‏`14121e11f` →
  `2d2ae8e2b` → ‏`654b51e5d` → ‏`1b34d8dcf` → ‏`5bad2cfdd` →
  `04589a2cb` → ‏`aa207c8ae` → ‏`c6bcc39a3` → ‏`35321e014`.

### حدود هذا التسليم (بصدق)
- مجموعة Windows لا تزال المجموعة البدئية (9 أهداف، ‏v8_base‏ = 6 TUs
  للفحص) — ليس الـ 564 مصدرًا الكاملة؛ المسار مُثبت الآن وتوسيع
  المانيفست عمل هندسي مباشر.
- أدوات التشخيص (خطوات المسبار/الأنبوب) بقيت في الـ workflow — مفيدة
  لكنها تضخم زمن خطوة البناء قليلاً؛ تُقلَّص بعد استقرار التوسعة.

### المهمة التالية (حسب ترتيب الاعتماديات)
1. ربط zig بـ MW عبر غلاف `MW_CXX` وبناء `v8_base` الكامل (564 مصدرًا)
   تحت MW وحده على Linux.
2. توسيع `mw_build_windows.json` نحو أهداف V8 أوسع الآن أن المسار أخضر.
3. سلسلة mksnapshot (المولّد الثالث) ثم الـ embedded blob.
