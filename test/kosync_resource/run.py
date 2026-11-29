import os
from pathlib import Path
import subprocess
import tempfile

root=Path(__file__).resolve().parents[2]
headers=Path(os.environ.get("ARDUINOJSON_DIR",root/".pio/libdeps/default/ArduinoJson/src"))
with tempfile.TemporaryDirectory() as tmp:
    exe=Path(tmp)/"kosync_resource"
    subprocess.run(["c++","-std=c++20","-Wall","-Wextra","-Werror","-Wno-unused-parameter",
                    "-I"+str(headers),"-I"+str(root/"test/kosync_resource/stubs"),
                    "-I"+str(root/"test/sync_extensions/stubs"),"-I"+str(root/"lib/KOReaderSync"),
                    "-I"+str(root/"lib/HttpHeader"),str(root/"lib/KOReaderSync/KOReaderSyncClient.cpp"),
                    str(root/"test/kosync_resource/KosyncResourceTest.cpp"),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("Native KOSync shared transport, auth, HTTP, redirects and response bounds: PASS")
