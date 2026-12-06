"""Zip a staged module directory with Unix permissions: mkzip.py <stage-dir> <out.zip>"""
import os
import sys
import zipfile


def main():
    stage, out = sys.argv[1], sys.argv[2]
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for root, _, files in os.walk(stage):
            for name in sorted(files):
                path = os.path.join(root, name)
                rel = os.path.relpath(path, stage).replace(os.sep, "/")
                with open(path, "rb") as fh:
                    data = fh.read()
                if rel.endswith((".sh", ".prop", "update-binary", "updater-script")) and b"\r\n" in data:
                    sys.exit(f"CRLF line endings in {rel}")
                info = zipfile.ZipInfo(rel)
                info.compress_type = zipfile.ZIP_DEFLATED
                executable = rel.endswith((".sh", "update-binary"))
                info.external_attr = (0o755 if executable else 0o644) << 16
                z.writestr(info, data)


if __name__ == "__main__":
    main()
