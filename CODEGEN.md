# CODEGEN.md — WebIDL / Code Generation: الحالة الفعلية

> آخر تحديث: 2026-12-03 — دورة «استعادة وتشغيل سلسلة توليد WebIDL».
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

## 2. خط الأنابيب — `tools/codegen/webidl_pipeline.py` (Tested)

ينسّخ استدعاءات `//third_party/blink/renderer/bindings/BUILD.gn` الرسمية حرفيًا
(نفس الوسائط، نفس المخرجات، نفس ترتيب المراحل)، ويدير 4 مراحل:

| المرحلة | الأداة | النتيجة الفعلية (2026-12-03، Python 3.11.2) |
|---|---|---|
| collect | `make_internal_settings.py` + `make_internal_runtime_flags.py` (توليد 2 IDL اختبار من json5) ثم `collect_idl_files.py` ×4 | **OK** — 2,235 IDL → 4 AstGroup pickles (~4s) |
| database | `build_web_idl_database.py` | **OK** — `web_idl_database.pickle` (14.3s) |
| generate | `generate_bindings.py` (11 مهمة: async_iterator…union) | **OK** — **5,859 ملف C++** (330s): core/v8 ‏2,257 + modules/v8 ‏3,599 + package initializers |
| validate | `validate_web_idl.py` | **OK** — «No new error» مقابل `idl_syntax_known_issues.txt` |

التشغيل:
```bash
python3 tools/codegen/webidl_pipeline.py --stage all   # أو collect|database|generate|validate
```
المخرجات تحت `gen/` (مستبعدة من Git عبر `.gitignore` — الكود المولد لا يُلتزم أبدًا؛ يُعاد توليده).

## 3. التصنيف الصارح للحالة

| الحالة | WebIDL bindings |
|---|---|
| **Generated** | ✅ 5,859 ملف C++ مولّد فعليًا من 2,235 IDL (قابل لإعادة إنتاج) |
| **Tested (أدوات)** | ✅ idl_parser ‏30/30؛ validate «No new error»؛ الخط الكامل ran بنجاح |
| **Compiled** | ❌ لم يُترجم أي ملف مولّد بعد — لا يوجد نظام C++ build بعد (MW مهمة تالية) |
| **Linked** | ❌ لم يُربط شيء |
| **Verified (تشغيلي)** | ❌ لا يمكن التحقق التشغيلي قبل البناء والربط |

## 4. حدود معروفة (Known limitations)

1. **مولّدات mojom/metagen/cmd_buffer مستعادة لكنها غير مدموجة في الخط بعد** — تحتاج تنسيقات استدعاء GN الخاصة بها (توثيق لاحق عند دمجها في MW).
2. `check_generated_file_list.py` و`generate_event_interface_names.py` لم تُشغَّلا بعد.
3. `extensions_webview` غير مضمّن (منصة WebView محذوفة عمدًا).
4. `--format_generated_files` معطّل (يتطلب clang-format) — الملفات مولّدة بتنسيق المولد الافتراضي.
5. التوليد غير الكاش: المولّدات تعيد الكتابة دون content-hash — MW سيضيف Incremental Generation + Build Fingerprint.
6. `third_party/blink` رابط رمزي في هذه الشجرة؛ بايت- bootstrap داخل `web_idl/__init__.py` و`bind_gen/__init__.py` يفترض مسارًا حقيقيًا، لذا يضبط `webidl_pipeline.py` ‏`PYTHONPATH` صراحةً (يكفي ولا يعدّل كود upstream).
7. التوليد اختُبر على Linux/Python 3.11؛ الهدف النهائي Windows/MSVC — المسارات posix-relative في وسائط الاستدعاء متوافقة، لكن إعادة الاختبار على Windows مطلوبة.

## 5. إعادة الإنتاج (Reproducibility)

- كل ملف مستعاد موثّق بـ `{repo, ref, blob SHA-1, sha256, bytes}` في سجلات provenance.
- لإعادة التعبئة: `python3 tools/upstream/fetch_upstream.py --scope tools/upstream/scopes/<scope>.json --dest .` (idempotent — يتحقق من الموجود ويتجاهله إن تطابق).
- قوائم IDL مشتقة من `idl_in_core.gni`/`idl_in_modules.gni` عند الـ commit المثبّت (الإجراء موثّق في سجل الدورة بـ `PROGRESS.md`).