#include "duckdb/main/extension_helper.hpp"

namespace duckdb {

void ExtensionHelper::LoadAllExtensions(DuckDB &db) {
    // No built-in extensions are statically linked in this build configuration.
    // To add extension support (e.g., httpfs, parquet, json):
    //   1. Build DuckDB with EXTENSION_STATIC_BUILD=1 and the desired extensions
    //   2. Or use DuckDB's loadable extension mechanism at runtime
    //
    // Extensions can still be loaded at runtime via:
    //   db.instance->LoadExtension("path/to/httpfs.duckdb_extension");
    (void)db;
}

} // namespace duckdb
