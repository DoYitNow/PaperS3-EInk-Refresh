// M5Stack PaperS3 only. Enable OPI PSRAM. No M5.Display or second LCD owner.
#include <papers3_refresh.h>
#include <cstring>

static bool present(papers3::Update mode) {
  // The buffer stays stable through a single recovery retry.
  bool ok = papers3::refresh(mode, papers3::BandTiming::paired);
  if (!ok) ok = papers3::refresh(mode, papers3::BandTiming::paired);
  papers3::releasePower();
  auto t = papers3::lastTiming();
  Serial.printf("%s  scans=%u  total=%u us\n", ok ? "OK" : "ERROR",
                unsigned(t.phases), unsigned(t.totalUs));
  return ok;
}

void setup() {
  Serial.begin(115200);
  auto *fb = papers3::initDisplay();
  if (!fb) { Serial.println("Display allocation or setup failed"); return; }
  // Draw 16 vertical gray bars. Each byte contains two equal pixels.
  for (int y = 0; y < 540; ++y)
    for (int x = 0; x < 960; x += 2)
      fb[y * 480 + x / 2] = (x / 60) * 0x11;

  if (present(papers3::Update::normal)) {  // first frame uses recovery
    delay(1500);
    memset(fb, 0xff, 480 * 540);
    for (int y = 150; y < 390; ++y) memset(fb + y * 480 + 70, 0, 340);
    if (present(papers3::Update::bandsAscending)) {
      delay(1500);
      for (int y = 240; y < 300; ++y) memset(fb + y * 480 + 130, 0xff, 220);
      present(papers3::Update::typing);
    }
  }
  papers3::endDisplay();
}

void loop() { delay(1000); }
