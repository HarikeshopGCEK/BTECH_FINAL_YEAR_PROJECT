Import("env")

# GCC 15 treats -Wtemplate-body in flatbuffers stl_emulation.h as an error.
env.Append(CXXFLAGS=["-Wno-template-body"])


def skip_unused_tflite_drivers(node):
    path = node.srcnode().get_abspath().replace("\\", "/")
    if "/TensorFlowLite_ESP32/src/bus/" in path or "/TensorFlowLite_ESP32/src/screen/" in path:
        return None
    return node


env.AddBuildMiddleware(skip_unused_tflite_drivers)
