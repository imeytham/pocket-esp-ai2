# ساخت ابری فریمور (بدون نصب ESP-IDF روی ویندوز)

این بسته هنوز فایل BIN کامپایل‌شده ندارد. برای ساخت، پوشه پروژه را در یک مخزن GitHub بارگذاری کنید؛ سپس از زبانه Actions گردش‌کار `Build ESP32-C3 firmware` را اجرا کنید. پس از موفقیت، در همان اجرای Action بخش Artifacts فایل `pocket-esp-ai-max9814-esp32c3-firmware` را دانلود کنید.

در خروجی، `merged-flash.bin` تصویر ادغام‌شده برای فلش کامل از آدرس صفر است؛ فایل‌های جداگانه bootloader، partition table و application نیز برای عیب‌یابی موجودند.

توجه: تا وقتی GitHub Actions واقعاً اجرا و build موفق نشود، هیچ‌کدام از فایل‌ها را BIN آزمایش‌شده تلقی نکنید. پس از دانلود merged-flash.bin، فلش از طریق ابزار تحت وب سازگار با Web Serial مانند ESP Web Tools ممکن است؛ مرورگر Chrome یا Edge و اجازه USB لازم است.
