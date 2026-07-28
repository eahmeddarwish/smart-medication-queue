# Smart Medication Queue | طابور صرف الجرعات الدوائية الذكي

![Arduino](https://img.shields.io/badge/Arduino-Mega-00979D?logo=arduino&logoColor=white)
![C++](https://img.shields.io/badge/C%2B%2B-Firmware-blue?logo=cplusplus)
![License](https://img.shields.io/badge/license-MIT-green)
![Status](https://img.shields.io/badge/status-bench--tested%20demo-yellow)

**Built by [Ahmed Darwish](mailto:eahmeddarwish@gmail.com)**

[Firmware](firmware/smart_medication_queue/smart_medication_queue.ino) · [Wiring](#-hardware--wiring--العتاد-والتوصيل) · [Honest limitations](#-honest-limitations--محدوديات-صادقة)

---

## 📋 Overview | نظرة عامة

**[English]**
A multi-patient medication reminder built on an Arduino Mega. It tracks up
to 5 independent dosing schedules **at the same time**, each with its own
LED, and lets a caregiver acknowledge any patient's dose in any order —
without freezing everyone else's countdown. A shared LCD shows whichever
patient needs attention right now, or the soonest upcoming dose when nobody
does.

This is a from-scratch rebuild of an earlier bench prototype. The rebuild's
whole point was fixing one specific bug: the original version *looked*
multi-patient, but a single blocking wait-for-button-press call meant only
one patient's timer actually ran at a time. See [Technical decisions](#-technical-decisions--قرارات-تقنية) below.

**[العربية]**
نظام تذكير بمواعيد الجرعات الدوائية لعدة مرضى في آنٍ واحد، مبني على
Arduino Mega. يتابع حتى 5 جداول جرعات مستقلة **في نفس الوقت**، لكل مريض
مؤشر LED خاص به، ويسمح لمقدّم الرعاية بتأكيد جرعة أي مريض بأي ترتيب — دون
تجميد عدّاد بقية المرضى. شاشة LCD مشتركة تعرض أي مريض يحتاج انتباهًا الآن،
أو أقرب جرعة قادمة إن لم يكن هناك من يحتاج.

هذه إعادة بناء كاملة لنموذج مخبري سابق. كان الهدف الكامل من إعادة البناء
إصلاح علّة واحدة تحديدًا: النسخة الأصلية *بدت* متعددة المرضى، لكن استدعاءً
واحدًا حاجزًا لانتظار ضغط الزر جعل عدّاد مريضٍ واحد فقط يعمل فعليًا في كل
مرة. راجع [القرارات التقنية](#-technical-decisions--قرارات-تقنية) أدناه.

![Smart Medication Queue state flow](docs/state_flow.png)

**[English]** *State flow: intake/interval setup, the non-blocking idle loop, five independent per-patient timers, the due-alert/acknowledge cycle, and the completion/clear path.*
**[العربية]** *مخطط تدفّق الحالة: الإدخال/ضبط الفاصل الزمني، حلقة الانتظار غير الحاجزة، خمسة عدّادات مستقلة لكل مريض، دورة التنبيه/التأكيد، ومسار الإتمام/المسح.*

---

## 🔧 Hardware & Wiring | العتاد والتوصيل

**[English]**

| Component | Pin(s) | Notes |
|---|---|---|
| 16×2 I2C LCD | I2C (SDA/SCL) | address `0x27` |
| Patient buttons ×5 | 25, 29, 33, 37, 41 | `INPUT_PULLUP`, one per patient |
| Patient LEDs ×5 | 23, 27, 31, 35, 39 | "dose due" indicator, one per patient |
| Potentiometer | A0 | sets the dose interval when adding a patient |
| Buzzer | A2 | shared across all patients |
| Completion LED | 2 (PWM) | fades while a finished patient awaits clearing |
| Clear button | A3 | clears a completed patient from the queue |

An Arduino Mega is used rather than an Uno purely for pin headroom — five
patients already need 10 digital pins plus the I2C bus, and growing
`MAX_PATIENTS` shouldn't mean immediately running out of I/O.

**[العربية]**

| المكوّن | البين(ات) | ملاحظات |
|---|---|---|
| شاشة LCD 16×2 عبر I2C | I2C (SDA/SCL) | العنوان `0x27` |
| أزرار المرضى ×5 | 25, 29, 33, 37, 41 | `INPUT_PULLUP`، زر لكل مريض |
| مؤشرات LED للمرضى ×5 | 23, 27, 31, 35, 39 | مؤشر "الجرعة مستحقة"، واحد لكل مريض |
| مقاومة متغيرة (بوتنشيومتر) | A0 | تضبط الفاصل الزمني للجرعة عند إضافة مريض |
| جرس (Buzzer) | A2 | مشترك بين كل المرضى |
| LED الإتمام | 2 (PWM) | يتلاشى (fade) أثناء انتظار مسح مريض أكمل جرعاته |
| زر المسح | A3 | يمسح مريضًا مكتملًا من الطابور |

استُخدم Arduino Mega بدل Uno لسبب واحد: مساحة البنات المتاحة — خمسة مرضى
يحتاجون فعليًا 10 بنات رقمية بالإضافة لناقل I2C، وزيادة `MAX_PATIENTS`
لاحقًا لا ينبغي أن تعني نفاد البنات فورًا.

---

## 🛠️ Technical decisions | قرارات تقنية

**[English]**

**A real concurrency bug, found and fixed.** The original prototype's dose
acknowledgment handler was:

```cpp
while (digitalRead(buttonPins[patientIndex]) == HIGH); // blocks the ENTIRE loop
```

This single line stopped the whole `loop()` — including `updateTimers()`
for every *other* patient — until that one button was pressed. A system
explicitly designed to track five patients independently was, in practice,
serialized to one patient at a time: if patient A's dose came due and
nobody pressed A's button immediately, patients B–E's countdowns visibly
froze on the display and their buzzer/LED alerts couldn't fire until A was
acknowledged. The same blocking pattern existed in the "patient completed"
removal flow.

The fix replaces every blocking `while` with a per-patient `alertActive`
flag checked once per loop pass (`handleAcknowledgeButtons()`), and a
`millis()`-based non-blocking fade for the completion LED
(`handleCompletionFlow()`). Now any patient's dose can be acknowledged in
any order, at any time, while every other patient's timer keeps running
exactly on schedule.

**Configurable dose interval, not hardcoded.** `MIN_INTERVAL_S`,
`MAX_INTERVAL_S`, and `INTERVAL_STEP_S` are named constants at the top of
the sketch — the original had these numbers inline inside the setup
function. Scaling to real medication intervals (hours instead of seconds)
is a one-line change.

**Intentional exception.** `flashMessage()` is still a short blocking
`delay()` — but only on the "patient added" / "patient cleared" / "queue
full" confirmation messages, never on the due-alert or completion path. A
one-off confirmation freezing the display for 1.5 seconds is a fine
trade-off; a medication alert freezing every other patient's timer is not.

**[العربية]**

**علّة تزامن حقيقية، اكتُشفت وأُصلحت.** معالج تأكيد الجرعة في النموذج
الأصلي كان:

```cpp
while (digitalRead(buttonPins[patientIndex]) == HIGH); // يجمّد الحلقة كاملة
```

هذا السطر الواحد كان يوقف `loop()` بالكامل — بما فيها `updateTimers()`
الخاصة بكل مريض *آخر* — إلى أن يُضغط ذلك الزر تحديدًا. نظامٌ صُمم صراحةً
ليتابع خمسة مرضى بشكل مستقل، كان عمليًا يتسلسل لمريضٍ واحد في كل مرة: لو
استحقت جرعة المريض A ولم يضغط أحد زره فورًا، تجمّدت عدّادات المرضى B–E
ظاهريًا على الشاشة ولم تعمل تنبيهاتهم (LED/الجرس) حتى تأكيد A. نفس نمط
الحجب كان موجودًا في مسار إزالة "المريض المكتمل" أيضًا.

الإصلاح استبدل كل `while` حاجز بعلَم `alertActive` خاص بكل مريض يُفحص مرة
واحدة في كل دورة (`handleAcknowledgeButtons()`)، وتلاشيًا (fade) غير حاجز
مبنيًا على `millis()` لـLED الإتمام (`handleCompletionFlow()`). الآن يمكن
تأكيد جرعة أي مريض بأي ترتيب وفي أي وقت، بينما تستمر عدّادات كل المرضى
الآخرين بالعمل بالضبط في موعدها.

**فاصل جرعة قابل للتهيئة، لا مُثبّت في الكود.** `MIN_INTERVAL_S` و
`MAX_INTERVAL_S` و`INTERVAL_STEP_S` ثوابت مسمّاة أعلى الملف — النسخة
الأصلية كانت تضع هذه الأرقام مباشرة داخل دالة الإعداد. التحجيم لفواصل
دوائية حقيقية (ساعات بدل ثوانٍ) تعديل سطر واحد فقط.

**استثناء متعمَّد.** `flashMessage()` ما زالت تستخدم `delay()` حاجزًا
قصيرًا — لكن فقط لرسائل تأكيد "أُضيف مريض"/"تم المسح"/"لا مساحة"، أبدًا في
مسار التنبيه أو الإتمام. تجميد الشاشة 1.5 ثانية لرسالة تأكيد لمرة واحدة
مقايضة مقبولة؛ تجميد عدّاد كل مريض آخر بسبب تنبيه دوائي ليس كذلك.

---

## ⚠️ Honest limitations | محدوديات صادقة

**[English]**
- **Demo timescale.** Intervals are in seconds (20–300s) so the full cycle
  fits a bench demo, not real hourly/daily medication schedules. Documented
  in the code comments, not hidden.
- **No persistence.** Patient queue state lives only in RAM — a power loss
  or reset clears every active patient. A real deployment needs EEPROM or
  external storage.
- **Shared buzzer.** One physical buzzer serves all patients; if two
  patients are simultaneously in a "due" or "completing" state, only one
  tone plays at a time. Each patient's LED still lights independently, so
  visual indication is never lost — only the audio cue can overlap.
- **Not a certified medical device.** This is a hobbyist/educational
  demonstration of embedded concurrency and queue management, not a
  clinical dosing system. It tracks *reminders*, not actual medication
  identity, dosage amount, or drug interactions.

**[العربية]**
- **مقياس زمني تجريبي.** الفواصل بالثواني (20–300 ثانية) ليتّسع الدور
  الكامل لعرض مخبري، لا لجداول دوائية حقيقية بالساعات/الأيام. موثّق في
  تعليقات الكود لا مخفيًا.
- **لا استمرارية للبيانات.** حالة طابور المرضى تعيش في الذاكرة (RAM) فقط —
  انقطاع الطاقة أو إعادة التشغيل يمسح كل مريض نشط. أي نشر فعلي يحتاج
  EEPROM أو تخزينًا خارجيًا.
- **جرس مشترك.** جرس فيزيائي واحد يخدم كل المرضى؛ لو مريضان في حالة
  "مستحقة" أو "إتمام" في آنٍ واحد، نغمة واحدة فقط تُسمع في كل لحظة. مؤشر
  LED الخاص بكل مريض يبقى مضيئًا بشكل مستقل رغم ذلك، فالإشارة البصرية لا
  تُفقد أبدًا — التداخل يقتصر على الصوت فقط.
- **ليس جهازًا طبيًّا معتمدًا.** هذا عرضٌ تعليمي/هوايةٍ لمفاهيم التزامن
  والطوابير في الأنظمة المدمجة، لا نظام صرف جرعات سريري. يتابع *تذكيرات*
  لا هوية الدواء الفعلية أو مقداره أو تفاعلاته الدوائية.

---

## 🚀 Getting started | البدء

**[English]**
1. Wire the components per the [table above](#-hardware--wiring--العتاد-والتوصيل).
2. Open `firmware/smart_medication_queue/smart_medication_queue.ino` in the
   Arduino IDE, install the `LiquidCrystal_I2C` library, select **Arduino
   Mega**, and upload.
3. Open the Serial Monitor at 9600 baud. Send `n` to add a patient, turn
   the potentiometer to set their dose interval, then press their button
   to confirm.
4. Repeat for up to 5 patients — watch each one's countdown run
   independently on the LCD, and acknowledge any due dose with that
   patient's button, in any order.

**[العربية]**
1. وصّل المكوّنات حسب [الجدول أعلاه](#-hardware--wiring--العتاد-والتوصيل).
2. افتح `firmware/smart_medication_queue/smart_medication_queue.ino` في
   Arduino IDE، ثبّت مكتبة `LiquidCrystal_I2C`، اختر **Arduino Mega**، وارفع
   الكود.
3. افتح Serial Monitor بسرعة 9600. أرسل `n` لإضافة مريض، أدر المقاومة
   المتغيرة لتحديد فاصل الجرعة، ثم اضغط زره للتأكيد.
4. كرّر لحتى 5 مرضى — راقب عدّاد كل واحد يعمل بشكل مستقل على الشاشة، وأكّد
   أي جرعة مستحقة بزر ذلك المريض، بأي ترتيب.

---

## 🗺️ Roadmap | خارطة الطريق

- [ ] **Phase 1** — EEPROM persistence across power loss
- [ ] **Phase 2** — real-time clock (RTC) for actual hour/day-scale scheduling
- [ ] **Phase 3** — per-patient buzzer tone/pattern so overlapping alerts stay distinguishable
- [ ] **Phase 4** — optional companion app (Bluetooth/serial) for remote queue viewing

---

## License | الترخيص

MIT — see [LICENSE](LICENSE).

## Author | المؤلف

**Ahmed Darwish**
[Email](mailto:eahmeddarwish@gmail.com) · [GitHub](https://github.com/eahmeddarwish)

---

<p align="center"><sub>⭐ If this concurrency fix saved you a debugging session, consider starring the repo.</sub></p>
