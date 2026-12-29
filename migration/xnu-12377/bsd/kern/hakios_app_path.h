#ifndef HAKIOS_APP_PATH_H
#define HAKIOS_APP_PATH_H

/* Match an app's own executable, excluding helpers and extensions inside its bundle. */
static inline bool
hakios_app_executable_path(const char *path)
{
	static const char containers[] = "/var/containers/Bundle/Application/";
	static const char *const app_roots[] = {
		"/Applications/",
		"/System/Applications/",
		"/var/staged_system_apps/",
		"/var/jb/Applications/",
		"/private/preboot/jb-rw/procursus/Applications/",
	};
	const char *bundle = NULL;

	if (strncmp(path, "/private/var/", sizeof("/private/var/") - 1) == 0) {
		path += sizeof("/private") - 1;
	}
	if (strncmp(path, containers, sizeof(containers) - 1) == 0) {
		const char *container = path + sizeof(containers) - 1;
		const char *slash = strchr(container, '/');

		if (slash != NULL && slash != container) {
			bundle = slash + 1;
		}
	} else {
		for (size_t i = 0; i < sizeof(app_roots) / sizeof(app_roots[0]); i++) {
			size_t length = strlen(app_roots[i]);

			if (strncmp(path, app_roots[i], length) == 0) {
				bundle = path + length;
				break;
			}
		}
	}
	if (bundle == NULL) {
		return false;
	}
	const char *slash = strchr(bundle, '/');
	return slash != NULL && slash - bundle > 4 &&
	       memcmp(slash - 4, ".app", 4) == 0 &&
	       slash[1] != '\0' && strchr(slash + 1, '/') == NULL;
}

#endif
