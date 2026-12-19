from pathlib import Path

Import("env")

project = Path(env.subst("$PROJECT_DIR"))
build = Path(env.subst("$BUILD_DIR"))
build.mkdir(parents=True, exist_ok=True)
header = build / "stimmy_web.h"
assets = {"DASHBOARD_HTML": "index.html", "DASHBOARD_CSS": "style.css", "DASHBOARD_JS": "app.js"}
parts = ["#pragma once\n#include <Arduino.h>\n"]
for symbol, filename in assets.items():
    content = (project / "web" / filename).read_text(encoding="utf-8")
    assert ')STIMMY_WEB"' not in content
    parts.append(f'const char {symbol}[] PROGMEM = R"STIMMY_WEB({content})STIMMY_WEB";\n')
text = "".join(parts)
if not header.exists() or header.read_text(encoding="utf-8") != text:
    header.write_text(text, encoding="utf-8")
env.Append(CPPPATH=[str(build)])
