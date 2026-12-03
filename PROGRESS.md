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
1. **نظام البناء MW** (الأولوية #4): هيكل C++17 أولي تحت `tools/mw/` — Module Registry،
   تحليل المانيفست، حل الاعتماديات (topological sort)، Build Fingerprint، واختبارات.
2. دمج مولّدات mojom في خط أنابيب codegen بعد دراسة استدعاءاتها من BUILD.gn الرسمية.
3. تشغيل `generate_event_interface_names.py` و`check_generated_file_list.py`.