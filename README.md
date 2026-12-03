# my-web-renderer — قاعدة مصدرية لمحرك Runtime مستقل لتشغيل تطبيقات الويب

مستودع مصدري مبني على **Chromium 158.0.8127.89** (`1de57fa19722fa6d6841d4f596c394d015580656`) / V8 **15.8.62.31**، مُعدّ ليكون قاعدة **Runtime مستقل لتشغيل تطبيقات الويب الحديثة** (React, Vue, Angular, Svelte, Next.js, Nuxt, SolidJS, Astro, Web Components, Canvas/WebGL/WebGPU) **دون واجهة متصفح تقليدية** (لا تبويبات، لا شريط عنوان، لا إشارات، لا سجل تصفح). المشروع موجّه مستقبلاً لبناء **Ultra Desktop Framework**.

> **حالة هذه المهمة:** فحص + تنظيف + استكمال مكونات + توثيق، ثم **نظام
> البناء الموحد MW (v0.4.0)**: أُزيلت منظومة بناء Chromium بالكامل ولا يوجد
> أي نظام بناء بديل — MW يملك الآن سلسلة توليد WebIDL/mojom/buildflags
> (‏`mw codegen`)، **وبعقود مخرجات مدققة لكل مولّد (MW-6d)**، **ويترجم ويربط ويشغّل فعليًا** أهداف C++ حقيقية
> (‏`mw build`): أهداف العرض (‏`examples/hello_mw`) **وأول كود محرك
> حقيقي — وحدات من V8 15.8: ‏`v8_base` + `v8_platform` + `v8_strings`
> + الاعتماديات المشتقة تجريبيًا (‏`absl_sync` 38 TU، ‏`simdutf`،
> googletest مستعاد blob-verified) وprobe بـ 27 فحصًا VERIFIED —
> MW-6b/6c، مع **عقود مخرجات مدققة للتوليد (MW-6d)** و**مسار
> Windows/MSVC مُجهَّز باختبارات CI (MW-7 — بلا أي ادعاء بناء محلي)**. شجرة
> Chromium نفسها (Blink/base) **لم تُبنَ بعد** — جدار مكتبة C++23 على هذا
> المضيف موثق بصدق (PROGRESS.md دورة 6)، والتقدم نحو Blink/V8 الكامل يمر
> عبر V8 أولًا. التفاصيل في [`BUILD_SYSTEM.md`](BUILD_SYSTEM.md)
> و[`PROGRESS.md`](PROGRESS.md).

---

## الوثائق المرجعية

| الوثيقة | المحتوى |
|---|---|
| [`PROJECT_AUDIT.md`](PROJECT_AUDIT.md) | تدقيق الحالة قبل وبعد التعديل والمقاييس |
| [`COMPONENT_INVENTORY.md`](COMPONENT_INVENTORY.md) | جرد المكونات الموجودة/المضافة/المحذوفة |
| [`DEPENDENCY_MAP.md`](DEPENDENCY_MAP.md) | خريطة الاعتماديات بين المكونات |
| [`REMOVED_FILES.md`](REMOVED_FILES.md) | سجل المحذوفات وأسبابها |
| [`MISSING_COMPONENTS.md`](MISSING_COMPONENTS.md) | النواقص وكيفية استكمالها والمتبقي |
| [`RUNTIME_ARCHITECTURE.md`](RUNTIME_ARCHITECTURE.md) | التصور المعماري للـ Runtime |
| [`WEB_PLATFORM_SUPPORT.md`](WEB_PLATFORM_SUPPORT.md) | مصفوفة دعم واجهات الويب |
| [`BUILD_SYSTEM_REMOVAL.md`](BUILD_SYSTEM_REMOVAL.md) | توثيق إزالة منظومة بناء Chromium |
| [`CODEGEN.md`](CODEGEN.md) | حالة سلسلة توليد WebIDL/Codegen (مستعادة + مُشغّلة + متحقق منها) |
| [`BUILD_SYSTEM.md`](BUILD_SYSTEM.md) | نظام البناء الموحد MW: المبدأ، الوضع الحالي (v0.4.0)، المسار، الحدود |
| [`tools/mw/`](tools/mw/) | ثنائي MW (C++17 بلا تبعيات): plan/fingerprint/doctor/codegen/build + الاختبارات |
| [`PROGRESS.md`](PROGRESS.md) | سجل دورات العمل (سجل حي) |
| [`THIRD_PARTY_LICENSES.md`](THIRD_PARTY_LICENSES.md) | تراخيص المكونات والمكتبات |
| [`docs/logs/`](docs/logs/) | السجلات الخام (JSON): حذف/إضافة/تنزيل/فحص |
| [`docs/provenance/`](docs/provenance/) | لقطة DEPS الأصلية + سجلات استعادة متحقق منها (blob SHA-1/sha256) |

### وثائق التقليم السابق (خط الأساس — محفوظة للسجل التاريخي)
`KEEP_ROOTS.md`, `DOWNLOADS.md`, `NEEDED_DEPS.md`, `CUT_DEPS.md`, `REACHABLE.txt`, `UNREACHABLE.txt`, `REMOVED.txt`, `MISSING_INCLUDES.txt`.

---

## المكونات الأساسية

- **العرض:** Blink (HTML/DOM/CSS/Style/LayoutNG/Paint/SVG/Forms/Canvas/Events/Editing/Workers/ServiceWorker/Streams/Animation).
- **JavaScript & WebAssembly:** V8 كامل (Ignition/Sparkplug/Maglev/TurboFan/Oilpan/Wasm) + gin.
- **الرسوميات:** Skia (Ganesh/Graphite) + ANGLE (WebGL 1/2) + **Dawn/Tint (WebGPU)** + SwiftShader + cc/viz/gpu + SPIRV-Tools/Cross + Vulkan.
- **الوسائط:** media (FFmpeg/libvpx/libaom/dav1d/Opus/FLAC) + WebAudio + WebCodecs + **Media Capture** + EME/CDM.
- **الاتصال اللحظي:** **WebRTC** كامل (pc/p2p/modules/rtc_base/dcsctp) + libsrtp + sframe.
- **الشبكة:** net (HTTP/1.1–3/TLS/QUIC/WebSocket) + **التحقق من الشهادات (net/cert + BoringSSL pki + root stores)** + proxy/reporting.
- **التخزين:** IndexedDB/CacheStorage/Blob/OPFS/localStorage (storage/sql/SQLite/LevelDB).
- **الأذونات والخدمات:** Permissions/Geolocation/Notifications/Push (واجهات + content).
- **النصوص:** ICU + HarfBuzz + FreeType (دعم كامل للعربية وRTL/BiDi والتشكيل).
- **البنية:** base/mojo/ipc/sandbox/url/crypto/ui(gfx/gl/ozone/aura/events/compositor)/services.

## ما أُزيل

- **منظومة بناء Chromium بالكامل:** GN/Ninja/GYP/gclient/depot_tools/autoninja + `BUILD.gn`/`*.gni`/`DEPS`/`OWNERS`/`DIR_METADATA`/`PRESUBMIT` + مولّدات codegen (مع الإبقاء على بيانات `.idl`/`.mojom`/`.json5` والرؤوس المصدرية `build/build_config.h`, `build/buildflag.h`).
- **وظائف المتصفح التقليدية** (من خط الأساس): التبويبات/شريط العنوان/الإشارات/السجل/الإعدادات/WebUI/الإضافات/المزامنة/الحسابات/Safe Browsing/التتبع/DevTools UI (أُبقي `ConsoleMessage` للتصحيح الأساسي).
- **منصات غير مدعومة:** Android/iOS/ChromeOS/Fuchsia.
- اختبارات/fuzzers/أمثلة/موارد غير ضرورية (مع حفظ كل التراخيص والاختبارات الأساسية الصغيرة).

## الفحص الساكن النهائي

- **342,227** تضمين `#include` محلول. المتبقي: رؤوس مولّدة وقت البناء (طبيعي)، أطر اختبار غير مضمّنة، منصات محذوفة، قطوع متعمدة موثّقة، وذيل اختياري صغير. التفاصيل في [`MISSING_COMPONENTS.md`](MISSING_COMPONENTS.md).
- **0** ملفات GN/Ninja/gclient/depot_tools متبقية؛ **0** استدعاءات لها في السكربتات.
- **335** ملف ترخيص محفوظ (لم يُحذف أي ترخيص).
- لا أسرار/مفاتيح، لا ملفات تنفيذية، لا مخرجات بناء.

## قيود وصدق

- التوافق التشغيلي الفعلي مع أطر الويب **غير متحقق** هنا (لا بناء/تشغيل)؛ المصفوفة تثبت وجود البنية المصدرية والاعتماديات ساكنياً.
- طبقة الـ Embedder ونظام البناء المستقل وcodegen وPush/CDM backend مسؤوليات مرحلة Ultra Desktop Framework المستقبلية.
