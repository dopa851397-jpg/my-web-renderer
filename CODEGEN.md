# CODEGEN.md — WebIDL / Code Generation: الحالة الفعلية

> آخر تحديث: 2026-12-03 — دورة MW-2 « توليد WebIDL تحت إدارة MW ».
> هذا يوثّق ما تم **تنفيذه وتشغيله واختباره فعليًا** في هذه الدورة، ويفصل بوضوح بين
> Generated / Compiled / Linked / Tested / Verified.

## 1. ما تم استعادته (Generated sources — Verified)

استُعيدت TOOLCHAIN بالكامل من المصدر الرسمي المثبّت عبر `tools/upstream/fetch_upstream.py`،
**كل ملف مُتحقق من سلامة بواسطة git blob SHA-1** (عنوان محتوائي، ليس اسم ملف)،
والسجلات في `docs/provenance/`:

| المكوّن | المصدر المثبّت | الحالة |
|---|---|---|
| `third_party/blink/renderer/bindings/scripts/` (bind_gen، web_idl، validator، 6 سكربتات entry) | chromium@`1de57fa1…` | مستعاد |
| `third_party/blink/renderer/build/scripts/` (178 ملفًا: blinkbuild، json5_generator، template_expander، مولّدات make_*، 52 قالب .tmpl) | chromium@`1de57fa1…` | مستعاد |
| `mojo/public/tools/{bindings,mojom}/` (216 ملفًا) | chromium@`1de57fa1…` | مستعاد — **لم يُشغّل بعد** |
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

## 3. التصنيف الصارح للحالة

| الحالة | WebIDL bindings |
|---|---|
| **Generated** | ✅ 5,856 ملف C++ مولّد فعليًا من 2,235 IDL (قابل لإعادة إنتاج؛ العدد مُتحقق من حالة MW) |
| **Generated — Incremental** | ✅ تحت إدارة MW ‏(MW-2): تخطٍ up-to-date ‏0.74s، استعادة cache ‏1.1s، إعادة كتابة فقط المتغير بايتيًا (5,855/5,856 لم تُمس) |
| **Tested (أدوات)** | ✅ idl_parser ‏30/30؛ validate «No new error»؛ ‏MW ‏219/219 فحص وحدة (incl. كاش/تدريجي/عزل المخرجات) |
| **Compiled** | ❌ لم يُترجم أي ملف مولّد بعد — محرك الترجمة/الربط C++ داخل MW ‏(MW-4) هو المهمة التالية |
| **Linked** | ❌ لم يُربط شيء |
| **Verified (تشغيلي)** | ❌ لا يمكن التحقق التشغيلي قبل البناء والربط |

## 4. حدود معروفة (Known limitations)

1. **مولّدات mojom/metagen/cmd_buffer مستعادة لكنها غير مدموجة في الخط بعد** — تحتاج تنسيقات استدعاء GN الخاصة بها (توثيق لاحق عند دمجها في MW).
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