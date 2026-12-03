# CODEGEN.md — WebIDL / Mojom / Code Generation: الحالة الفعلية

> آخر تحديث: 2026-12-03 — دورتا MW-2 « توليد WebIDL تحت إدارة MW » وMW-3
> « توليد mojom تحت إدارة MW ». هذا يوثّق ما تم **تنفيذه وتشغيله واختباره
> فعليًا** في هاتين الدورتين، ويفصل بوضوح بين Generated / Compiled / Linked /
> Tested / Verified.

## 1. ما تم استعادته (Generated sources — Verified)

استُعيدت TOOLCHAIN بالكامل من المصدر الرسمي المثبّت عبر `tools/upstream/fetch_upstream.py`،
**كل ملف مُتحقق من سلامة بواسطة git blob SHA-1** (عنوان محتوائي، ليس اسم ملف)،
والسجلات في `docs/provenance/`:

| المكوّن | المصدر المثبّت | الحالة |
|---|---|---|
| `third_party/blink/renderer/bindings/scripts/` (bind_gen، web_idl، validator، 6 سكربتات entry) | chromium@`1de57fa1…` | مستعاد |
| `third_party/blink/renderer/build/scripts/` (178 ملفًا: blinkbuild، json5_generator، template_expander، مولّدات make_*، 52 قالب .tmpl) | chromium@`1de57fa1…` | مستعاد |
| `mojo/public/tools/{bindings,mojom}/` (216 ملفًا) | chromium@`1de57fa1…` | مستعاد — **يُشغَّل الآن تحت MW (MW-3، القسم 2ب)** |
| `v8/tools/metagen/` (17 ملفًا) + `v8/tools/snapshot/compare_mksnapshot_output.py` | v8/v8@`b601a234…` (tag 15.8.62.31 = `v8_revision` في DEPS) | مستعاد — **لم يُشغّل بعد** |
| `gpu/command_buffer/build_cmd_buffer_lib.py` | chromium@`1de57fa1…` | مستعاد — **لم يُشغّل بعد** |
| `tools/idl_parser/` (lexer+parser+اختبارات) | chromium@`1de57fa1…` | مستعاد — **اختُبر: 30/30 ناجحة** |
| `third_party/mako`, `third_party/pyjson5`, `third_party/ply` | chromium@`1de57fa1…` | مستعادة (vendored) |
| `third_party/markupsafe` 3.0.4، `third_party/jinja2` 3.1.6 | PyPI (sdist، SHA256 مثبت) | مُتجّران — السجل في `docs/provenance/pypi_vendored.json` |
| **591 ملف IDL مفقود** (47 core + 544 modules) حسب القوائم الساكنة الرسمية `idl_in_{core,modules}.gni` | chromium@`1de57fa1…` | مستعاد — السجل في `docs/provenance/blink_missing_idls_restore.json` |

**استُثني عمدًا** (وفق سياسة إزالة بنية بناء Chromium): `BUILD.gn`/`*.gni`/`DEPS`/`OWNERS`/`DIR_METADATA`/`PRESUBMIT.py`.
قوائم الـ IDL الساكنة حُوّلت إلى بيانات محايدة: `tools/codegen/idl_lists/{core,core_for_testing,modules,modules_for_testing}.txt`
(2,182 production + 53 for_testing = 2,235 إدخالًا، كلها موجودة على القرص).

## 2. خط الأنابيب — المسار الرسمي: `mw codegen` (MW-2، Tested)

**المسار الرسمي للتوليد هو الآن MW نفسه**: `tools/mw/mw codegen --root .` يدير
السلسلة كاملة (9 مولدات مسجلة في `tools/codegen/mw_codegen.json`) مع كاش
content-hash وقاعدة حالة ومخزن CAS وتخطٍ تدريجي —أما `webidl_pipeline.py`
فبقي مرجعًا مستقلًا أوليًا (نفس الاستدعاءات الحرفية) لكن لا يُستخدم للبناء.

كل مولّد في السجل يحاكي **استدعاءً رسميًا واحدًا** من
`//third_party/blink/renderer/bindings/BUILD.gn` عند chromium@`1de57fa1…`
(نفس الوسائط حرفيًا؛ MW يدير الحالة والاعتماديات والكاش والنتائج فقط):

| المولّد | الأداة الأصلية | الدور |
|---|---|---|
| `test_idl_internal_settings` / `test_idl_internal_runtime_flags` | `make_internal_settings.py` / `make_internal_runtime_flags.py` | توليد 2 IDL اختبار من json5 |
| `collect_core` / `collect_core_for_testing` / `collect_modules` / `collect_modules_for_testing` | `collect_idl_files.py` ×4 | 2,235 IDL → 4 AstGroup pickles |
| `web_idl_database` | `build_web_idl_database.py` | قاعدة web_idl الموحدة |
| `generate_bindings` | `generate_bindings.py` (11 مهمة في استدعاء واحد مثبت) | 5,856 ملف C++ |
| `validate_web_idl` | `validate_web_idl.py` | «No new error» مقابل known-issues |

النتائج الفعلية تحت MW (2026-12-03، نفس الآلة، ‏gen/ فارغ تمامًا):

| القياس | القيمة |
|---|---|
| بناء كامل من الصفر | **5m50s** (collect ‏×4 ‏+ database 14s + generate ‏324s + validate) |
| إعادة تشغيل دون تغيير (فحص up-to-date) | **0.74s** — لا يُشغَّل أي مولّد |
| استعادة كاملة من build cache (بعد revert) | **1.1s** — `from_cache=true`، صفر تشغيل سكربتات |
| تغيير IDL واحد (probe) | المولّدات المستقلة (4) بقيت up-to-date؛ السلسلة المعتمدة فقط أُعيدت؛ **5,855 من 5,856 مخرجًا متطابقة بايتيًا ⇒ صفر إعادة كتابة (mtime محفوظ)** |
| تحقّق | «No new error»؛ `codegen-verify` ‏0 مشكلات؛ كشف drift عند التلاعب بأحد المخرجات |

التشغيل:
```bash
tools/mw/mw codegen        --root .    # البناء (تدريجي دائمًا)
tools/mw/mw codegen-plan   --root .    # ماذا سيُشغَّل ولماذا (بدون تنفيذ)
tools/mw/mw codegen        --root . --task generate_bindings --force
tools/mw/mw codegen-verify --root .    # المخرجات مطابقة لآثارها المسجلة؟
tools/mw/mw codegen-clean  --root . --all
```

الحالة في `.mw/state/codegen.json` (حالة كل مولّد + build cache)، الكاش في
`.mw-cache/objects/` ‏(CAS)، السجلات الكاملة في `.mw/logs/<gen>.log` — كلها
مستبعدة من Git. المخرجات في `gen/` (المجلد الجذري للتوليد الرسمي).

**تصحيح عدد**: الإصدارات السابقة من هذا المستند ذكرت «5,859 ملف C++»؛ العدد
المُتحقق به الآن عبر حالة MW ‏(5,856 blob في CAS لمهمة generate + verify نظيف)
هو **5,856**: ‏core/v8 ‏2,257 + modules/v8 ‏3,599 (‏2,927 ‏.cc + 2,929 ‏.h)، بالإضافة
إلى 5 pickles وسيطة + نتيجة validate + 2 IDL اختبار. التفصيل لكل مجلد
(2,257/3,599) كان متسقًا دائمًا؛ رقم 5,859 كان يتضمن 3 ملفات متبقية من
تشغيل تجريبي أقدم قبل أن يملك التوليد حالة/تنظيفًا — الحالة الآن مصدرها MW نفسه.

## 2ب. خط أنابيب mojom — MW-3 (Tested على حقيقي)

**المصدر الرسمي للاستدعاءات** (دُرس من الشجرة المثبّتة + GitHub عند
chromium@`1de57fa1…`، مرجع فقط — لا منطق GN/Ninja نُقل):
`mojo/public/tools/bindings/mojom.gni` (قالب `mojom()`، سطر 537) و
`mojo/public/tools/bindings/BUILD.gn` (action ‏`precompile_cpp_templates`).

**السلسلة الموصولة حاليًا**: هدف `//mojo/public/mojom/base` ‏(42 ملف
`.mojom`، القائمة في `tools/codegen/mojom_lists/base.txt`) — 5 مولدات في
`tools/codegen/mw_codegen_mojom.json`:

| المولّد | يحاكي | المخرجات |
|---|---|---|
| `mojom_precompile_cpp_templates` | action ‏`precompile_cpp_templates` | ‏`cpp_templates.zip` |
| `mojom_parse_base` | parser action ‏(`mojom_parser.py`) | 42 ملف `-module` |
| `mojom_cpp_message_ids` | generator_cpp_message_ids action | 42 × `-shared-message-ids.h` |
| `mojom_cpp_shared` | generator_shared action | 7 × `-shared*` لكل ملف |
| `mojom_generate_base_cpp` | main generator action ‏(`-g c++`) | ‏`.h/.cc/-forward.h/-import-headers.h/-test-utils.h` |

**7 مولدات catalog-only** ‏(`enabled=false` — تُوصف وتُدقَّق عبر `codegen-plan`
لكن لا تُنفَّذ أبدًا، وفق قاعدة «لا يُحذف مولّد دون إثبات عدم حاجته»):
precompile/generate لـ ‏Java وTypeScript وJS، و`generate_type_mappings.py`.

**تكيفات محايدة موثقة** (تُحفظ الدلالة، ولا يُنقل منطق GN):
1. ‏`-d ""` + مدخلات filelist نسبية لجذر المستودع ≡ إعادة مطابقة المسارات
   التي يفعلها GN عبر `rebase_path(…, root_build_dir)` — لأن
   `RelativePath` تحل المسارات نسبةً إلى cwd (= جذر المستودع عبر MW).
2. ‏`stage_copy` ‏(`gen/mojo/public/mojom/base::mojo/public/mojom/base`) يعكس
   مخرجات الـ parser إلى شجرة المولّد ≡ `root_gen_dir` المشترك في GN.
3. ‏`--check-imports` حُذف: يستهلك `build_metadata` مولّدًا داخل GN فقط
   (لا وجود له خارج GN)؛ فحص الاستيرادات معطّل والباقي حرفي.
4. ‏`--typemap` لا يُمرر لهدف base: لا يملك type maps مخصصة (أُثبت بتوليد
   ناجح بدونه؛ عند توصيل هدف يملك typemaps يُمرر كما في GN).

**النتائج الفعلية** (2026-12-03، بعد دمج السجلين في `mw codegen`):

| القياس | القيمة |
|---|---|
| أول بناء (WebIDL + mojom معًا) | ‏9 + 5 مولدات؛ ‏`gen/mojo/` = **589 ملفًا** (‏462 ‏.h + 84 ‏.cc + 42 ‏`-module` + zip) بحجم 3.3MB |
| إعادة تشغيل مستقرة | ‏**14/14 up-to-date** في ~1s، ‏`outputs_sha256` ثابت بايتيًا عبر 3 تشغيلات متتالية |
| Probe تعليق في `wstring.mojom` | السلسلة أُعيدت (المدخلات تغيّرت) لكن **صفر إعادة كتابة** — التعليقات لا تصل الـ AST، فكل المخرجات متطابقة بايتيًا (CAS) |
| Probe دلالي ‏(struct جديد `MwProbeStruct`) | parse: 1 كتابة/41 متطابق؛ shared: **5 كتابة**؛ generate: **3 كتابة**؛ message-ids: 0 (wstring بلا interfaces — صحيح)؛ precompile: up-to-date |
| Probe غير صالح (parse fail) | ‏**تلوّث اعتماديات ninja-style**: المولدات الثلاثة التالية رُفضت بـ «dependency did not build in this run» ولا up-to-date زائف |
| revert إلى الحالة الأصلية | ‏`cache-hit` ‏للمولّد الذي عاد لمدخلاته الأصلية (استعادة من CAS دون تشغيل) |
| اختبارات الوحدة | ‏**265/265** ‏(incl. ‏`TestCodegenStagedInputs`: ‏stage_copy/scan_exclude/catalog/تلوّث/كاش) |

**حدود صادقة**: التوليد لكل هدف base كامل (لا حبيبات per-mojom بعد — أي
تغيير في أي `.mojom` يعيد تشغيل مولّدات base الأربعة، لكن CAS يمنع أي إعادة
كتابة بايتية)؛ أهداف mojom الأخرى (‏1,158 ملفًا خارج base) لم تُوصَل بعد —
تُضاف عند الحاجة الفعلية لمخرجاتها في ترجمة Blink ‏(MW-3b).

## 3. التصنيف الصارح للحالة

| الحالة | WebIDL bindings | mojom (base) |
|---|---|---|
| **Generated** | ✅ 5,856 ملف C++ مولّد فعليًا من 2,235 IDL (قابل لإعادة إنتاج؛ العدد مُتحقق من حالة MW) | ✅ 589 ملفًا في `gen/mojo/` (462 ‏.h + 84 ‏.cc + 42 ‏`-module` + templates zip) |
| **Generated — Incremental** | ✅ تحت إدارة MW ‏(MW-2): تخطٍ up-to-date ‏0.74s، استعادة cache ‏1.1s، إعادة كتابة فقط المتغير بايتيًا (5,855/5,856 لم تُمس) | ✅ تحت إدارة MW ‏(MW-3): probe دلالي ⇒ 9 إعادة كتابة من 589 (wstring فقط)؛ revert ⇒ cache-hit؛ comment-probe ⇒ صفر إعادة كتابة |
| **Tested (أدوات)** | ✅ idl_parser ‏30/30؛ validate «No new error»؛ ‏MW ‏265/265 فحص وحدة (incl. كاش/تدريجي/عزل المخرجات/stage_copy/catalog) | ✅ نفس مجموعة الفحوص + تشغيل حقيقي على 42 mojom مع تلوث اعتماديات مُثبت |
| **Compiled** | ❌ لم يُترجم أي ملف مولّد بعد — محرك الترجمة/الربط C++ داخل MW ‏(MW-4) هو المهمة التالية | ❌ نفسه الوضع |
| **Linked** | ❌ لم يُربط شيء | ❌ |
| **Verified (تشغيلي)** | ❌ لا يمكن التحقق التشغيلي قبل البناء والربط | ❌ |

## 4. حدود معروفة (Known limitations)

1. **مولّدات metagen/cmd_buffer مستعادة لكنها غير مدموجة في الخط بعد** — أما
   mojom فقد دُمج جزئيًا في MW-3 (هدف `base` فقط؛ بقية الأهداف تُضاف عند
   الحاجة، انظر القسم 2ب وحدوده).
2. `check_generated_file_list.py` و`generate_event_interface_names.py` لم تُشغَّلا بعد.
3. `extensions_webview` غير مضمّن (منصة WebView محذوفة عمدًا).
4. `--format_generated_files` معطّل (يتطلب clang-format) — الملفات مولّدة بتنسيق المولد الافتراضي.
5. ~~التوليد غير الكاش~~ **محلول في MW-2**: ‏`mw codegen` يملك الآن Incremental
   Generation + build cache + دمج الحالة في Build Fingerprint ‏(v2). يبقى ملاحظة
   صدق: تغيير تعليق في IDL يغيّر بايتات الـ pickle ‏(web_idl يحفظ مواضع المصدر)
   فيعيد تشغيل السلسلة — لكن CAS يمنع إعادة كتابة أي مخرج متطابق بايتيًا.
6. `third_party/blink` رابط رمزي في هذه الشجرة؛ بايت- bootstrap داخل `web_idl/__init__.py` و`bind_gen/__init__.py` يفترض مسارًا حقيقيًا، لذا يضبط `webidl_pipeline.py` ‏`PYTHONPATH` صراحةً (يكفي ولا يعدّل كود upstream).
7. التوليد اختُبر على Linux/Python 3.11؛ الهدف النهائي Windows/MSVC — المسارات posix-relative في وسائط الاستدعاء متوافقة، لكن إعادة الاختبار على Windows مطلوبة.

## 5. إعادة الإنتاج (Reproducibility)

- كل ملف مستعاد موثّق بـ `{repo, ref, blob SHA-1, sha256, bytes}` في سجلات provenance.
- لإعادة التعبئة: `python3 tools/upstream/fetch_upstream.py --scope tools/upstream/scopes/<scope>.json --dest .` (idempotent — يتحقق من الموجود ويتجاهله إن تطابق).
- قوائم IDL مشتقة من `idl_in_core.gni`/`idl_in_modules.gni` عند الـ commit المثبّت (الإجراء موثّق في سجل الدورة بـ `PROGRESS.md`).
- التوليد نفسه حتمي القياس: `mw fingerprint --codegen-state .mw/state/codegen.json`
  يعطي بصمة v2 تغطي حالة المولّدات (نفس الحالة ⇒ نفس البصمة دائمًا؛ أي تغيير
  في أي مخرج مولّد يغيّرها).
- لعزل كامل: `mw codegen-clean --root . --all` ثم `mw codegen --root .`
  يعيد بناء كل شيء من الصفر (القياس الموثّق أعلاه: 5m50s).

## 6. عقود المخرجات — تدقيق MW-6d (Tested)

**المبدأ: الخروج 0 وحده ليس كافيًا أبدًا.** أي مولّد قد ينجح (exit 0) وينتج
مخرجات ناقصة/فارغة/مبتورة/بلا الوسوم المتوقعة — والفحص اكتشف أن
`EnumerateStagingOutputs` **يتخطى بصمت** الملفات المعلنة التي لم تُنتج.
MW-6d يغلق هذا بعقد `contract` لكل مولّد في السجل (بيانات مع توثيق مصدر):

```json
"contract": {
  "min_files": 5856,                  // إجمالي المخرجات >= N
  "min_bytes": 500,                   // حجم كل مخرج >= N (يكشف الفارغ/المبتور)
  "contains": ["DO NOT EDIT"],        // كل مخرج يحتوي كل وسم (بايتات خام)
  "magic_hex": "504b0304",            // بايتات البداية المطلوبة (hex)
  "expect": ["cpp_templates.zip"],    // ملفات محددة يجب تسجيلها
  "notes": "مصدر الوسوم/الأرضيات"     // توثيق provenance
}
```

**الإنفاذ في موضعين:**
1. `RunGenerator` — **قبل** أي CAS put أو تسجيل حالة: التشغيل المخالف يُعلَّم
   `failed` مع قائمة البنود (12 بندا + "... وN أخرى")، ولا يُلمس `gen/` إطلاقًا.
2. `mw codegen-verify` — إعادة فحص المخرجات المسجلة على القرص: `missing` /
   `drift` / `contract` (حجم، وسوم، magic) + بنود count/expect، مع حقل
   `detail` قابل للقراءة فيخرج AMر الأوامر كـ JSON.

العقد **سياسة تدقيق وليس دلالة مولّد**: مستثنى من `ToIdentityJson` ⇒ تعديل
عقد لا يُلزم أي إعادة تشغيل (أُثبت: `mw codegen` بعد إضافة العقود = 0 تشغيل،
و`codegen-plan`: 23/23 up-to-date + 7 catalog كما كان).

**العقود المسجلة (23 مولّدًا، رُوجعت مقابل 100% من المخرجات المسجلة):**

| السلسلة | المولدات | البنود الرئيسية | المصدر |
|---|---|---|---|
| WebIDL | 9 | الربائط: ‏5856 ملفًا × ("DO NOT EDIT" + "generate_bindings.py")، حد 500B (أصغر مدقَّق 703B)؛ ‏pickles: magic ‏`800495` (pickle proto-4) + "web_idl" + أرضيات حجم ≈50% من المدقَّق؛ مولّدا test-IDL: اقتباس القالب في الترويسة؛ **المدقق الرسمي `validate_web_idl` نفسه جزء من السلسلة** ومخرجُه محل عقد | تدقيق 2026-12-03 |
| mojom | 5 نشطة | ربط cpp: ‏546 × "do not edit" (تحققت الحالة الحرفية 546/546×3)، حد 200B (أصغر مدقَّق 251B)؛ وحدات parser: ‏42 × magic ‏`800595` (pickle proto-5 — эмبيريقي، مضيف Python 3.11)، حد 400B (أصغر مدقَّق 444B)؛ قوالب zip: magic ‏`504b0304`، حد 500KB | نفسه |
| buildflags | 9 | كل ترويسة: "BUILDFLAG_INTERNAL_" (وPA: "PA_BUILDFLAG_INTERNAL_")، حد 200B (أصغر مدقَّق 327B)؛ **المدقق**: ‏`write_buildflag_header.py` ذاتي التحقق (exit≠0 على أعلام خاطئة) | نفسه |

**حقن فشل على الشجرة الحقيقية (نُفّذ، لم يُنظر إليه):**
- بتر ‏`v8_abort_controller.cc` إلى 100B ⇒ ‏`codegen-verify` أبلغ `drift` +
  بند عدّ العقد (‏5855/5856) ⇒ ‏`mw codegen` **استعاد من الكاش في 1.3s**
  (بلا إعادة تشغيل المولّد ذو الـ6 دقائق): ‏`from_cache: true`،
  ‏1 written / 5855 identical ⇒ الملف مطابق بايتيًا (‏`cmp`) ⇒ verify = 0.

**الاختبارات:** ‏`TestCodegenContracts` — ‏97 فحصًا جديدًا (المجموع 489/489):
ستة مولدات مخالِفة (نقص عدد/فارغ 0B/بلا وسم/magic خاطئ/magic hex غير صالح/
expect ناقص) **فشلت كلها رغم exit 0**، ولا شيء وصل `gen/` أو الحالة؛
المولّد السليم نجح وتحققت مخرجاته؛ البتر بعد نجاح ⇒ `drift` + عقد؛
**إضافة عقد بعد التسجيل** ⇒ verify يكتشف الملف الفارغ المسجَّل بينما
**لا إعادة تشغيل** (الهوية لم تتغير)؛ إصلاح السكربت مع العقد ⇒ إعادة
تشغيل + حذف المخرجات القديمة (‏stale) + verify نظيف.

**صديق "الـ validator حيث يتوفر":** سلسلة WebIDL تملك مدقق Chromium الرسمي
(‏`validate_web_idl` — يعمل داخل السلسلة ومخرجُه محل عقد)؛ سكربت buildflags
ذاتي التحقق؛ **لا يوجد مدقق mojom مستقل مستعاد** — عقوده وسوم بنيوية فقط
(موثق بصدق، لا ادعاء).
