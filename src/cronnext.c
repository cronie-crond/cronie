/*
    cronnext - calculate the time cron will execute the next job
    Copyright (C) 2016 Marco Migliori <sgerwk@aol.com>

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License along
    with this program; if not, write to the Free Software Foundation, Inc.,
    51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 
    The GNU General Public License can also be found in the file
    `COPYING' that comes with the Anacron source distribution.
*/

#include "config.h"

#define MAIN_PROGRAM

#include <stdlib.h>
#include <unistd.h>
#include <sys/stat.h>
#include <string.h>
#include <pwd.h>
#include <errno.h>
#include <inttypes.h>

#include "globals.h"
#include "funcs.h"
#include "cron-paths.h"

/* flags to crontab search */
#define ENTRIES  0x01			// print entries
#define CRONTABS 0x02			// print crontabs
#define SYSTEM   0x04			// include system crontab
#define ALLJOBS  0x08			// print all jobs in interval

#ifdef WITH_INOTIFY
void set_cron_watched(int fd) {
/* empty stub */
	(void)fd;
}
#endif

void do_command(entry *e, user *u) {
/* empty stub */
	(void)e;
	(void)u;
}

#ifdef WITH_SELINUX
int get_security_context(const char *name, int crontab_fd,
			 security_context_t *rcontext, const char *tabname) {
/* empty stub */
	(void)name;
	(void)crontab_fd;
	(void)tabname;
	*rcontext = NULL;
	return 0;
}

void free_security_context(security_context_t *scontext) {
/* empty stub */
	(void)scontext;
}
#endif

/*
 * print entry flags
 */
const char *flagname[]= {
	"MIN_STAR",
	"HR_STAR",
	"DOM_STAR",
	"DOW_STAR",
	"WHEN_REBOOT",
	"DONT_LOG"
};

void printflags(char *indent, int flags) {
	size_t f;
	int first = 1;

	printf("%s    flagnames:", indent);
	for (f = 0; f < sizeof(flagname)/sizeof(char *);  f++)
		if (flags & (int)1 << f) {
			printf("%s%s", first ? " " : "|", flagname[f]);
			first = 0;
		}
	printf("\n");
}

/*
 * print a string as a YAML double-quoted scalar
 */
static void print_yaml_string(const char *value) {
	const unsigned char *p = (const unsigned char *) value;

	putchar('"');
	for (; *p != '\0'; p++) {
		switch (*p) {
		case '"':
			fputs("\\\"", stdout);
			break;
		case '\\':
			fputs("\\\\", stdout);
			break;
		case '\b':
			fputs("\\b", stdout);
			break;
		case '\f':
			fputs("\\f", stdout);
			break;
		case '\n':
			fputs("\\n", stdout);
			break;
		case '\r':
			fputs("\\r", stdout);
			break;
		case '\t':
			fputs("\\t", stdout);
			break;
		default:
			if (*p < 0x20 || *p == 0x7f)
				printf("\\x%02X", *p);
			else
				putchar(*p);
		}
	}
	putchar('"');
}

/*
 * print a crontab entry
 */
void printentry(char *indent, entry *e, time_t next) {
	printf("%s  - user: %s\n", indent, e->pwd->pw_name);
	printf("%s    cmd: ", indent);
	print_yaml_string(e->cmd);
	printf("\n");
	printf("%s    flags: 0x%02X\n", indent, e->flags);
	printflags(indent, e->flags);
	printf("%s    delay: %d\n", indent, e->delay);
	printf("%s    next: %ld\n", indent, (long)next);
	printf("%s    nextstring: ", indent);
	printf("%s", asctime(localtime(&next)));
}

/*
 * print a crontab data
 */
void printcrontab(user *u) {
	printf("  - user: \"%s\"\n", u->name);
	printf("    crontab: %s\n", u->tabname);
	printf("    system: %d\n", u->system);
	printf("    entries:\n");
}

/*
 * basic algorithm: iterate over time from now to 8 year ahead in default steps
 * of 1 minute, checking whether time matches a crontab entry at each step (8
 * years is the largest interval between two crontab matches)
 *
 * to save iterations, use larger steps if month or day don't match the entry:
 * - if the month doesn't match, skip to 00:00 of the first day of next month
 * - for the day, avoid the complication of the different length of months: if
 *   neither the day nor the next day match, increase time of one day
 */

/*
 * check whether time matches day of month and/or day of week; when either
 * field uses '*' syntax both bitmaps must match, otherwise either bitmap may
 * match. This mirrors the dom/dow logic in cron.c. The bitmap still matters
 * for stepped forms using a star with a step value, even though the corresponding STAR flag is
 * set.
 */
int matchday(entry *e, time_t time) {
	struct tm current;

	localtime_r(&time, &current);

	if (e->flags & (DOM_STAR | DOW_STAR))
		return bit_test(e->dom, current.tm_mday - 1) &&
			bit_test(e->dow, current.tm_wday);
	return bit_test(e->dom, current.tm_mday - 1) ||
		bit_test(e->dow, current.tm_wday);
}

/*
 * next time matching a crontab entry
 */
time_t nextmatch(entry *e, time_t start, time_t end) {
	time_t time;
	struct tm current;

	for (time = start; time <= end; ) {
		localtime_r(&time, &current);

		/* month doesn't match: move to 1st of next month */
		if (!bit_test(e->month, current.tm_mon)) {
			current.tm_mon++;
			if (current.tm_mon >= 12) {
				current.tm_year++;
				current.tm_mon = 0;
			}
			current.tm_mday = 1;
			current.tm_hour = 0;
			current.tm_min = 0;
			current.tm_isdst = -1;
			time = mktime(&current);
			continue;
		}

		/* neither the current nor the next calendar day match: skip ahead */
		{
			struct tm nextday = current;
			time_t tomorrow;

			/*
			 * Anchor at local noon before adding 24 hours.  Across a DST
			 * transition this stays within the following calendar day, unlike
			 * adding 24 hours to a late-evening timestamp.
			 */
			nextday.tm_hour = 12;
			nextday.tm_min = 0;
			nextday.tm_sec = 0;
			nextday.tm_isdst = -1;
			tomorrow = mktime(&nextday) + 24 * 60 * 60;
			localtime_r(&tomorrow, &nextday);

			nextday.tm_hour = 0;
			nextday.tm_min = 0;
			nextday.tm_sec = 0;
			nextday.tm_isdst = -1;
			tomorrow = mktime(&nextday);

			if (!matchday(e, time) && !matchday(e, tomorrow)) {
				time = tomorrow;
				continue;
			}
		}

		/* if time matches, return time;
		 * check for month is redundant, but check for day is
		 * necessary because we only know that either time
		 * or time+1day match */
		if (bit_test(e->month, current.tm_mon) &&
			matchday(e, time) &&
			bit_test(e->hour, current.tm_hour) &&
			bit_test(e->minute, current.tm_min)
		)
			return time;

		/* skip to next minute */
		time += 60;
	}

	return -1;
}

/*
 * next time matching a crontab entry, evaluated in the entry's CRON_TZ
 * when one is set, like crond does
 */
time_t nextmatch_tz(entry *e, time_t start, time_t end) {
	char *job_tz, *orig_tz;
	time_t next;

	job_tz = env_get("CRON_TZ", e->envp);
	if (job_tz == NULL || *job_tz == '\0')
		return nextmatch(e, start, end);

	orig_tz = getenv("TZ");
	if (orig_tz != NULL)
		orig_tz = strdup(orig_tz);
	setenv("TZ", job_tz, 1);
	tzset();

	next = nextmatch(e, start, end);

	if (orig_tz != NULL) {
		setenv("TZ", orig_tz, 1);
		free(orig_tz);
	} else
		unsetenv("TZ");
	tzset();

	return next;
}

/*
 * match a user against a list
 */
int matchuser(char *user_name, char *list) {
	char *pos;
	size_t l = strlen(user_name);

	for (pos = list; (pos = strstr(pos, user_name)) != NULL; pos += l) {
		if ((pos != list) && (*(pos - 1) != ','))
			continue;
		if ((pos[l] != '\0') && (pos[l] != ','))
			continue;
		return 1;
	}
	return 0;
}

/*
 * find the next scheduled job
 */
time_t cronnext(cron_db database,
		time_t start, time_t end,
		char *include, char *exclude, char *command, int flags) {
	time_t closest, next;
	user *u;
	entry *e;
	char *indent = "";

	if (flags & CRONTABS) {
		printf("crontabs:\n");
		indent = "    ";
	}
	else if (flags & ALLJOBS)
		printf("jobs:\n");

	/* find the next scheduled time */
	closest = -1;
	for (u = database.head; u; u = u->next) {
		if (include && !matchuser(u->name, include))
			continue;
		if (exclude && matchuser(u->name, exclude))
			continue;
		if (!(flags & SYSTEM) && u->system)
			continue;

		if (flags & CRONTABS)
			printcrontab(u);

		for (e = u->crontab; e; e = e->next) {
			if (command && strstr(e->cmd, command) == NULL)
				continue;
			for (next = nextmatch_tz(e, start, end);
			     next <= end;
			     next = nextmatch_tz(e, next + 60, end)) {
				if (next < 0)
					break;
				if (closest < 0 || next < closest)
					closest = next;
				if (flags & ENTRIES)
					printentry(indent, e, next);
				if (! (flags & ALLJOBS))
					break;
			}
		}
	}

	return closest;
}

/*
 * load installed crontabs and/or crontab files
 */
cron_db database(int installed, char **additional) {
	cron_db db = {NULL, NULL, (time_t) 0};
	struct passwd pw;
	int fd;
	struct stat ss;
	user *u;

	if (installed)
		load_database(&db);

	for ( ; *additional != NULL; additional++) {
		fd = open(*additional, O_RDONLY);
		if (fd == -1) {
			perror(*additional);
			continue;
		}
		fstat(fd, &ss);
		if (S_ISDIR(ss.st_mode)) {
			fprintf(stderr, "%s is a directory - skipping\n", *additional);
			close(fd);
			continue;
		}
		memset(&pw, 0, sizeof(pw));
		pw.pw_name = *additional;
		pw.pw_passwd = "";
		pw.pw_dir = ".";
		u = load_user(fd, &pw, *additional, *additional, *additional);
		if (u == NULL) {
			printf("cannot load crontab %s\n", *additional);
			continue;
		}
		link_user(&db, u);
	}

	return db;
}

void usage() {
	fprintf(stderr, "Find the time of the next scheduled cron job.\n");
	fprintf(stderr, "Usage:\n");
	fprintf(stderr, " cronnext [options] [file ...]\n");
	fprintf(stderr, "\n");
	fprintf(stderr, "Options:\n");
	fprintf(stderr, " -i users  include only the crontab of these users\n");
	fprintf(stderr, " -e users  exclude the crontab of these users\n");
	fprintf(stderr, " -s        do not include the system crontab\n");
	fprintf(stderr, " -a        examine installed crontabs even if files are given\n");
	fprintf(stderr, " -t time   start from this time (seconds since epoch)\n");
	fprintf(stderr, " -q time   end check at this time (seconds since epoch)\n");
	fprintf(stderr, " -j cmd    only check jobs that contain cmd as a substring\n");
	fprintf(stderr, " -l        print next jobs to be executed\n");
	fprintf(stderr, " -c        print next execution of each job\n");
	fprintf(stderr, " -f        print all jobs executed in the given interval\n");
	fprintf(stderr, " -h        this help\n");
	fprintf(stderr, " -V        print version and exit\n");
}

/*
 * Parse a time argument, in seconds since the Epoch, for option opt.
 * The value is a time_t: reading it with atoi() into an int truncated every
 * time from 2038-01-19 on, and overflowed in the + 59 rounding just below
 * INT_MAX.  Exits on a malformed or unrepresentable value instead of
 * silently answering for a different time.
 */
static time_t parse_time_arg(const char *opt, const char *arg) {
	char *endptr;
	intmax_t val;

	errno = 0;
	val = strtoimax(arg, &endptr, 10);
	if (errno != 0 || endptr == arg || *endptr != '\0' ||
	    (intmax_t)(time_t) val != val || val > INTMAX_MAX - 60) {
		fprintf(stderr, "invalid time for %s: %s\n", opt, arg);
		usage();
		exit(EXIT_FAILURE);
	}
	return (time_t) val;
}

static void free_db(cron_db *db) {
	user *u, *next_user;

	for (u = db->head; u != NULL; u = next_user) {
		next_user = u->next;
		free_user(u);
	}
	db->head = db->tail = NULL;
}

/*
 * main
 */
int main(int argn, char *argv[]) {
	int opt;
	char *include, *exclude, *command;
	int flags;
	time_t start, next, end = 0;
	int endtime, printjobs;
	cron_db db;
	int installed = 0;

	include = NULL;
	exclude = NULL;
	command = NULL;
	flags = SYSTEM;
	endtime = 0;
	printjobs = 0;
	start = (time(NULL) + 59) / 60 * 60;

	while (-1 != (opt = getopt(argn, argv, "i:e:ast:q:j:lcfhV"))) {
		switch (opt) {
		case 'i':
			include = optarg;
			break;
		case 'e':
			exclude = optarg;
			break;
		case 'a':
			installed = 1;
			break;
		case 's':
			flags &= ~SYSTEM;
			break;
		case 't':
			start = (parse_time_arg("-t", optarg) + 59) / 60 * 60;
			break;
		case 'q':
			end = parse_time_arg("-q", optarg) / 60 * 60;
			endtime = 1;
			break;
		case 'j':
			command = optarg;
			break;
		case 'l':
			printjobs = 1;
			break;
		case 'c':
			flags |= ENTRIES | CRONTABS;
			break;
		case 'f':
			flags |= ALLJOBS | ENTRIES;
			break;
		case 'h':
			usage();
			return EXIT_SUCCESS;
		case 'V':
			puts(PACKAGE_STRING);
			return EXIT_SUCCESS;
		default:
			fprintf(stderr, "unrecognized option: %s\n",
				argv[optind - 1]);
			usage();
			exit(EXIT_FAILURE);
		}
	}

	if (flags & ALLJOBS && !endtime) {
		fprintf(stderr, "no ending time specified: -f requires -q\n");
		usage();
		exit(EXIT_FAILURE);
	}

	/* maximum match interval is 8 years:
	 * crontab has '* * 29 2 *' and we are on 1 March 2096:
	 * next matching time will be 29 February 2104 */
	if (!endtime)
		end = start + 8 * 12 * 31 * 24 * 60 * 60;

	/* debug cron */
	if (flags & CRONTABS) {
		printf("spool: %s\n", SPOOL_DIR);
		set_debug_flags("");
	}
	/* "load,pars" for debugging loading and parsing, "" for nothing
	   see globals.h for symbolic names and macros.h for meaning */

	/* load database */
	db = database(installed || argv[optind] == NULL, argv + optind);

	/* find time of next scheduled command */
	next = cronnext(db, start, end, include, exclude, command, flags);

	/* print time */
	if (next == -1) {
		free_db(&db);
		return EXIT_FAILURE;
	}
	printf("next: %ld\n", (long) next);

	/* print next jobs */
	if (printjobs) {
		printf("nextjobs:\n");
		cronnext(db, next, next, include, exclude, command, (flags & SYSTEM) | ENTRIES);
	}

	free_db(&db);
	return EXIT_SUCCESS;
}

