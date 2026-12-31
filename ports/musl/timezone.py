"""Notice replacement of the system tzfile in running musl applications."""
from pathlib import Path
import sys

source, target = map(Path, sys.argv[1:])
s = source.read_text().replace('#include <stdint.h>', '#include <stdint.h>\n#include <sys/stat.h>')
s = s.replace('static void do_tzset()\n{', '''static struct stat localtime_stat;
static int localtime_seen;

static void do_tzset()
{''')
before = '\tif (old_tz && !strcmp(s, old_tz)) return;'
after = '''	/* A desktop timezone change replaces /etc/localtime without changing
	 * TZ in already running processes. Keep explicit per-process TZ values
	 * cached normally and reload the system tzfile when its inode changes. */
	int same_file = 1;
	if (!strcmp(s, "/etc/localtime")) {
		struct stat now = {0};
		int exists = !stat(s, &now);
		same_file = exists == localtime_seen && (!exists ||
			(now.st_ino == localtime_stat.st_ino && now.st_dev == localtime_stat.st_dev &&
			 now.st_mtim.tv_sec == localtime_stat.st_mtim.tv_sec &&
			 now.st_mtim.tv_nsec == localtime_stat.st_mtim.tv_nsec));
		localtime_stat = now;
		localtime_seen = exists;
	}
	if (same_file && old_tz && !strcmp(s, old_tz)) return;'''
if before not in s:
    raise SystemExit('musl timezone cache changed upstream')
target.write_text(s.replace(before, after))
