file(READ "${INPUT}" CLASS_HEX HEX)
string(REGEX REPLACE "(..)" "0x\\1," CLASS_BYTES "${CLASS_HEX}")
file(WRITE "${OUTPUT}" "#pragma once\ninline constexpr unsigned char zmlJniBootstrap[] = {${CLASS_BYTES}};\n")
