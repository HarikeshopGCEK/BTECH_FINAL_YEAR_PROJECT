from pathlib import Path
import argparse


def main():
    parser = argparse.ArgumentParser(description="Embed a TFLite model as a C++ byte array.")
    parser.add_argument("model", type=Path, help="Path to the .tflite model")
    parser.add_argument("output", type=Path, help="Output C++ header path")
    args = parser.parse_args()

    model_bytes = args.model.read_bytes()
    rows = [
        "    " + ", ".join(f"0x{value:02x}" for value in model_bytes[offset:offset + 12])
        for offset in range(0, len(model_bytes), 12)
    ]
    header = (
        "#pragma once\n"
        "#include <cstddef>\n"
        "#include <cstdint>\n\n"
        "alignas(16) const unsigned char g_soc_model[] = {\n"
        + ",\n".join(rows)
        + "\n};\n"
        "constexpr size_t g_soc_model_len = sizeof(g_soc_model);\n"
    )
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(header, encoding="ascii")
    print(f"Wrote {len(model_bytes)} model bytes to {args.output}")


if __name__ == "__main__":
    main()