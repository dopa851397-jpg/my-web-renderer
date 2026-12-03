# BUILD_SYSTEM.md — نظام البناء الموحد MW: المعمارية والمسار

> القرار المعماري الملزم (القسم الخامس من ميثاق المشروع): **نظام بناء واحد فقط**.
> MW يدير دورة المشروع كاملة. لا GN، لا Ninja، لا GYP، لا gclient/depot_tools
> (أُزيلت بالكامل — انظر `BUILD_SYSTEM_REMOVAL.md`).

## 1. المبدأ

MW هو المدير المركزي لكل شيء: اكتشاف المشروع، تحليل المانيفستات، Module
Registry، حل الاعتماديات، Precision Build، تنسيق الـ codegen، الترجمة والربط،
الكاش، البناء التزايدي، الاختبارات، التغليف، وإنتاج تطبيق Windows النهائي.
المترجمات والمربطات الخارجية (MSVC/clang/lINK.exe) **أدوات يستدعيها MW**،
وليست نقاط دخول مستقلة.

اللغة: **C++17** للأدوات الجديدة (بدون تبعيات خارجية — بما فيها JSON و
SHA-256 المضمّنة داخليًا) لضمان بناء هرمسي (hermetic) على Windows بدون
مدير حزم. تُبقى أدوات Python القائمة (خط أنابيب WebIDL في `tools/codegen/`)
حتى يثبت بديل موثوق — الاستبدال تدريجي وبعد المقارنة، وليس حذفًا جماعيًا.

## 2. الوضع الحالي (v0.3.0 — نواة + MW-2/MW-3 codegen)

```
tools/mw/
  src/json.{h,cpp}        JSON صارم + dump قانوني (مفاتيح مرتبة) للهاشينغ
  src/sha256.{h,cpp}      SHA-256 (متجهات FIPS 180-4 مختبَرة)
  src/manifest.{h,cpp}    نموذج mw.json + Module Registry
  src/resolve.{h,cpp}     محلل Precision Build: اختيار من الميزات، إغلاق
                          الاعتماديات الانتقالي، قواعد أمان الاستبعاد،
                          ترتيب طوبولوجي حتمي، كشف الدورات
  src/fingerprint.{h,cpp} Build Fingerprint حتمي (v1) + دمج حالة codegen (v2)
  src/filehash.{h,cpp}    هاشات محتوى: ملفات/مجلدات/مجموعات/قوائم IDL
                          (يستثني __pycache__ و*.pyc) + كتابة ذرية
  src/cas.{h,cpp}         مخزن محتوى-عنواني (CAS): objects/<2hex>/<sha>،
                          إزالة تكرار، Materialize حسب المحتوى
  src/process.{h,cpp}     مشغّل عمليات POSIX (fork/exec + pipes + timeout)؛
                          نافذة MSVC مع MW-4 (هيكل صريح غير مكتمل بعد)
  src/codegen.{h,cpp}     MW-2/3: سجل المولّدات، ختم المدخلات، قاعدة حالة،
                          تخطٍ تدريجي، build cache، CAS materialization،
                          إزالة مخرجات بايتة، stage_copy (مدخلات مرحلية
                          مشتركة)، scan_exclude، مولّدات catalog فقط
                          (enabled=false)، verify/clean
  src/main.cpp            CLI: version | plan | fingerprint | doctor |
                          codegen | codegen-plan | codegen-verify | codegen-clean
  tests/test_mw.cpp       اختبارات الوحدة — 265 فحصًا (make test)
  examples/               registry مبدئي يعكس RUNTIME_ARCHITECTURE.md + تطبيق مثال
  Makefile                bootstrap لثنائي mw نفسه فقط (ليس نظام بناء ثانيًا)

tools/codegen/mw_codegen.json          سجل مولّدات WebIDL (9 مولدات، كل واحد
                                       يحاكي استدعاءً رسميًا واحدًا من Chromium
                                       158 حرفيًا)
tools/codegen/mw_codegen_mojom.json    سجل MW-3: سلسلة //mojo/public/mojom/base
                                       (5 مولدات موصولة + 7 catalog للتدقيق)
tools/codegen/mojom_lists/base.txt     قائمة الـ 42 ملف .mojom الأساسية
```

ما ينفذه فعليًا الآن:
- `mw plan` — يحل اختيار الوحدات من الميزات المطلوبة، يسجل **سبب تضمين/استبعاد
  كل وحدة**، ويرتب أوامر البناء طوبولوجيًا بحتمية.
- `mw fingerprint` — بصمة بناء حتمية: SHA-256 على (بايتات المانيفست + بايتات
  الـ registry + الخطة القانونية)، ومع `--codegen-state` تدمج بصمة حالة
  codegen (المخطط v2).
- `mw doctor` — تدقيق بيئة/مصادر (المجلدات الجذرية، سكربتات codegen، أدوات
  المسار، ومخرجات `gen/`).
- **`mw codegen` (MW-2/MW-3)** — يملك دورة حياة codegen كاملة: يحمّل ويدمج
  كل السجلات (WebIDL + mojom؛ `--registry` قابل للتكرار للتجاوز)، ويشغّل
  المولّدات الموصولة بترتيب الاعتماديات، يختم مدخلات كل مولّد (قوائم
  المدخلات الكاملة + السكربتات + المجلدات الأدواتية + `stage_copy` +
  المخرجات الوسيطة)، يكتب في مجلد staging معزول، يخزن كل مخرج في CAS، ثم
  materialize فقط الملفات المتغيرة إلى `gen/` (الملفات المتطابقة محتفظًا
  بـ mtime)، يزيل المخرجات الباتة، يسجل الحالة في
  `.mw/state/codegen.json`، ويتخطى أي مولّد لم تتغير مدخلاته — مع build
  cache يعيد البناء من الكاش دون تشغيل السكربتات إطلاقًا. مولّدات mojom
  الموصولة حاليًا: سلسلة `//mojo/public/mojom/base` (precompile → parse →
  message-ids/shared/generate) — 589 ملفًا في `gen/mojo/` (462 .h + 84 .cc
  + 42 ‏`-module` + zip القوالب).

قواعد السلامة المطبقة في المحلّل (حسب ميثاق القسم السادس):
1. لا يمكن استبعاد وحدة **إلزامية** (غير موسومة optional).
2. لا يمكن استبعاد وحدة يعتمد عليها أي وحدة مختارة.
3. ميزة مطلوبة غير مقدمة من أي وحدة مختارة = خطأ صريح.
4. اعتمادية مجهولة (غير موجودة في الـ registry) = خطأ صريح.
5. الدورات تُكشف وتُبلّغ بأسماء الوحدات الداخلة فيها.
6. كل إدخال/استبعاد يحمل سببًا مقروءًا.

قواعد السلامة المطبقة في codegen (MW-2):
1. استدعاءات المولّدات الأصلية **لا تُعدَّل أبدًا** — MW يدير الحالة
   والاعتماديات والكاش والنتائج فقط.
2. فشل مولّد يلوّث سلسلة الاعتماديات (لا يُبلَّغ عنها up-to-date).
3. المخرجات الفاشلة لا تُنشر أبدًا (تبقى في staging ثم تُحذف؛ gen/ لا يلمس).
4. كل حالة/كاش حتمي: نفس المدخلات ⇒ نفس الهاشات عبر التشغيلات والعمليات.

## 3. المسار (Roadmap) — بالاعتماديات

| المرحلة | المحتوى | الاعتمادية |
|---|---|---|
| ~~**MW-2**~~ | **منجز ✅ (v0.2.0)**: `mw codegen` يملك WebIDL codegen كاملًا — سجل مولّدات معلني (`tools/codegen/mw_codegen.json`)، ختم مدخلات content-hash، CAS، build cache، تخطٍ تدريجي، إزالة بايت، verify/clean، دمج في البصمة (v2). `webidl_pipeline.py` بقي كمرجع مستقل لكن `mw codegen` هو المسار الرسمي | v0.1.0 ✅ |
| ~~**MW-3**~~ | **منجز ✅ (v0.3.0)**: سلسلة `//mojo/public/mojom/base` موصولة في `mw codegen` (5 مولدات تحاكي استدعاءات `mojom.gni` الرسمية) + 7 مولّدات أخرى مسجلة catalog-only للتعديل دون حذف. التكامل عبر `stage_copy` (بديل محايد لـ `root_gen_dir` المشترك) و`scan_exclude` — بلا نقل منطق GN/Ninja. مُختبر: 265 فحصًا + تشغيل حقيقي (589 مخرجًا) | MW-2 ✅ |
| **MW-3b** | توسيع mojom: أهداف إضافية (component/mojom_type_helpers…) وقوائم IDL أوسع عند الحاجة الفعلية لمولّدات Blink | MW-3 ✅ |
| **MW-4** | أداة ترجمة C++ للمضيف: driver يستدعي MSVC (cl.exe) على Windows وclang/g++ على المضيف، مع response files وdependency tracking (.d) + كاش object files | MW-2 ✅ |
| **MW-5** | Build cache + incremental: تخزين مخرجات حسب البصمة، إعادة استخدام عند تطابق المحتوى | MW-4 |
| **MW-6** | Graph ترجمة الوحدات من `examples/module_registry.json` الحقيقي: مسارات مصدر كل وحدة من الشجرة (blink/v8/skia/…) بدل الأسماء المجردة | MW-4 |
| **MW-7** | Packaging: إنتاج تطبيق Windows مستقل (bundle + entry point + أيقونة) | MW-5/6 |
| **MW-8** | Reports: أحجام، اعتماديات، fingerprint diff بين بناءين | MW-5 |

ملاحظة: المرحلتان 4+6 هما أطول مسار (ترجمة Blink/V8 كاملة ضخمة)؛ سيتم
البدء بأهداف صغيرة قابلة للقياس (مثل: ترجمة unit واحدة، ثم مكتبة core، ...)
بدون ادعاءات الإنجاز الكامل.

## 4. سياسة الـ Bootstrap

`tools/mw/Makefile` يبني **ثنائي mw نفسه فقط** على المضيف (نفس فلسفة
bootstrapping GN في upstream). بعد البناء، أي مهمة بناء داخل المستودع تمر
بـ `mw`. على Windows: `cl.exe` عبر Developer Command Prompt (يدعمه MW-4).

## 5. ما لا يفعله MW (حدود واضحة)

- لا يستبدل دلالات مولّدات upstream (WebIDL/mojom تبقى كما هي — انظر CODEGEN.md).
- لا يلتزم الكود المولد في Git (`gen/` مستبعد).
- لا invokes GN/Ninja/gclient/depot_tools (صفر استدعاءات — كما وثّق
  BUILD_SYSTEM_REMOVAL.md).