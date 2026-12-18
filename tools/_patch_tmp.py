# temporary patch script
from pathlib import Path

p = Path(r"C:\Users\glute\source\repos\OwOEsp\OwOEsp\core\SigScan.cpp")
c = p.read_text(encoding="utf-8", errors="replace")
old = (
    "vm_done:\n"
    '    printf("[sigscan] %d/%d per Signatur (%d schon fixiert, Rest: Updater/Cache)\\n",\n'
    "           ok, kSigCount, already);\n"
    "}"
)
new = (
    "vm_done:\n"
    "    // ViewAngles = CSGOInput + 0x688 (Abstand seit Monaten stabil). Wenn\n"
    "    // SigScan CSGOInput live gefunden hat, ViewAngles daraus ableiten und\n"
    "    // locken — sonst bleibt der a2x-Wert stale und Arrow/Bhop/Trigger sterben.\n"
    "    if (offsets::dwCSGOInput) {\n"
    "        const uintptr_t va = offsets::dwCSGOInput + 0x688;\n"
    "        if (va != offsets::dwViewAngles) {\n"
    '            offsetsupdater::LockValue("dwViewAngles", va);\n'
    '            printf("[sigscan] dwViewAngles           = 0x%llX (CSGOInput+0x688)\\n",\n'
    "                   (unsigned long long)va);\n"
    "        }\n"
    "    }\n"
    '    printf("[sigscan] %d/%d per Signatur (%d schon fixiert, Rest: Updater/Cache)\\n",\n'
    "           ok, kSigCount, already);\n"
    "}"
)
if old not in c:
    print("SigScan OLD NOT FOUND")
    i = c.find("vm_done:")
    print(repr(c[i:i+180]))
else:
    p.write_text(c.replace(old, new, 1), encoding="utf-8", newline="\n")
    print("OK sigscan")
