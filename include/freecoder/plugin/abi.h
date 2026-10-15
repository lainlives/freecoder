/*
 * freecoder plugin C ABI.
 *
 * Dynamically loaded plugins (shared libraries / DLLs) export exactly one
 * symbol, `freecoder_plugin_entry`, which returns a descriptor table. The host
 * uses this ABI so that plugins built against a compatible C++ standard library
 * can be loaded without exposing C++ type information across the boundary.
 *
 * ABI version is checked by the host before any other symbol is used.
 */

#ifndef FREECODER_PLUGIN_ABI_H
#define FREECODER_PLUGIN_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Bump whenever the descriptor layout below changes. */
#define FREECODER_PLUGIN_ABI_VERSION 1u

#if defined(_WIN32)
#define FREECODER_EXPORT __declspec(dllexport)
#else
#define FREECODER_EXPORT __attribute__((visibility("default")))
#endif

/** Plain-C view of a plugin's identity metadata. */
typedef struct freecoder_plugin_metadata {
  uint32_t abi_version;
  const char* id;
  const char* name;
  const char* version;
  const char* author;
  const char* description;
  /** NUL-separated list of dependency ids, terminated by an empty string. */
  const char* const* dependencies;
  size_t dependency_count;
} freecoder_plugin_metadata;

/*
 * Opaque plugin instance. The host treats this as an `IPlugin*`; the plugin
 * module is responsible for the concrete type.
 */
typedef struct freecoder_plugin_instance freecoder_plugin_instance;

/*
 * Entry points. Every dynamic plugin must export these three symbols.
 *
 * `create`  constructs the plugin instance (never returns NULL on success).
 * `destroy` tears the instance down and frees it.
 * `metadata` returns the static metadata table (valid for process lifetime).
 */
typedef freecoder_plugin_instance* (*freecoder_plugin_create_fn)(void);
typedef void (*freecoder_plugin_destroy_fn)(freecoder_plugin_instance*);
typedef const freecoder_plugin_metadata* (*freecoder_plugin_metadata_fn)(void);

/** The single exported symbol a plugin module must provide. */
typedef struct freecoder_plugin_entrypoint {
  uint32_t abi_version;
  freecoder_plugin_create_fn create;
  freecoder_plugin_destroy_fn destroy;
  freecoder_plugin_metadata_fn metadata;
} freecoder_plugin_entrypoint;

/** Name of the exported symbol the host looks up via dlsym/GetProcAddress. */
#define FREECODER_PLUGIN_ENTRY_SYMBOL "freecoder_plugin_entry"

typedef const freecoder_plugin_entrypoint* (*freecoder_plugin_entry_fn)(void);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* FREECODER_PLUGIN_ABI_H */
