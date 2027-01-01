/* Declarations for pj_getopt.
   Copyright (C) 1989,90,91,92,93,94,96,97,98 Free Software Foundation, Inc.
   This file is part of the GNU C Library.

   The GNU C Library is free software; you can redistribute it and/or
   modify it under the terms of the GNU Library General Public License as
   published by the Free Software Foundation; either version 2 of the
   License, or (at your option) any later version.

   The GNU C Library is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
   Library General Public License for more details.

   You should have received a copy of the GNU Library General Public
   License along with the GNU C Library; see the file COPYING.LIB.  If not,
   write to the Free Software Foundation, Inc., 59 Temple Place - Suite 330,
   Boston, MA 02111-1307, USA.  */

#ifndef __PJ_GETOPT_H__
#define __PJ_GETOPT_H__ 1

/**
 * @file getopt.h
 * @brief Command line option parser, derived from GNU getopt.
 */

/**
 * @defgroup PJLIB_UTIL_GETOPT Getopt
 * @ingroup PJLIB_TEXT
 * @brief Command line option parser, derived from GNU getopt
 * @{
 *
 * These functions parse command line options as the GNU C library's
 * getopt(), getopt_long() and getopt_long_only() do, with the names
 * prefixed with pj_. Call them repeatedly until they return -1.
 */

#ifdef  __cplusplus
extern "C" {
#endif

/**
 * For communication from pj_getopt() to the caller.
 * When pj_getopt() finds an option that takes an argument,
 * the argument value is returned here.
 * Also, when the ordering is RETURN_IN_ORDER,
 * each non-option ARGV-element is returned here.
 */

extern char *pj_optarg;

/**
 * Index in ARGV of the next element to be scanned.
 * This is used for communication to and from the caller
 * and for communication between successive calls to pj_getopt().
 *
 * On entry to pj_getopt(), zero means this is the first call; initialize.
 *
 * When pj_getopt() returns -1, this is the index of the first of the
 * non-option elements that the caller should itself scan.
 *
 * Otherwise, pj_optind communicates from one call to the next
 * how much of ARGV has been scanned so far.
 */

extern int pj_optind;

/** Set to an option character which was unrecognized. */

extern int pj_optopt;

/**
 * Describe the long-named options requested by the application.
 * The longopts argument to pj_getopt_long() or pj_getopt_long_only() is a
 * vector of struct pj_getopt_option terminated by an element containing a
 * name which is zero.
 *
 * The field has_arg is:
 * no_argument          (or 0) if the option does not take an argument,
 * required_argument    (or 1) if the option requires an argument,
 * optional_argument    (or 2) if the option takes an optional argument.
 *
 * If the field flag is not NULL, it points to a variable that is set
 * to the value given in the field val when the option is found, but
 * left unchanged if the option is not found.
 *
 * To have a long-named option do something other than set an int to
 * a compiled-in constant, such as set a value from pj_optarg, set the
 * option's flag field to zero and its val field to a nonzero
 * value (the equivalent single-letter option character, if there is
 * one).  For long options that have a zero flag field, pj_getopt()
 * returns the contents of the val field.
 */
struct pj_getopt_option
{
  /** The name of the long option, without the leading dashes. */
  const char *name;
  /* has_arg can't be an enum because some compilers complain about
     type mismatches in all the code that assumes it is an int.  */
  /** Whether the option takes an argument: no_argument,
      required_argument or optional_argument. */
  int has_arg;
  /** If not NULL, the variable to set to val when the option is found. */
  int *flag;
  /** The value to return, or to store in *flag. */
  int val;
};

/* Names for the values of the `has_arg' field of `struct pj_getopt_option'.  */

/** The option does not take an argument. */
# define no_argument            0
/** The option requires an argument. */
# define required_argument      1
/** The option takes an optional argument. */
# define optional_argument      2


/**
 * Process the arguments in ARGV (ARGC of them, minus the program name) for
 * the options given in shortopts.
 *
 * Return the option character from shortopts just read.  Return -1 when
 * there are no more options.  For unrecognized options, or options
 * missing arguments, pj_optopt is set to the option letter, and '?' is
 * returned.
 *
 * The shortopts string is a list of characters which are recognized option
 * letters, optionally followed by colons, specifying that that letter
 * takes an argument, to be placed in pj_optarg.
 *
 * If a letter in shortopts is followed by two colons, its argument is
 * optional.  This behavior is specific to the GNU getopt.
 *
 * The argument "--" causes premature termination of argument
 * scanning, explicitly telling pj_getopt() that there are no more
 * options.
 *
 * If shortopts begins with "--", then non-option arguments are treated as
 * arguments to the option '\0'.  This behavior is specific to the GNU
 * getopt.
 *
 * @param argc      The number of arguments, as given to main().
 * @param argv      The arguments, as given to main().
 * @param shortopts The option letters, as described above.
 *
 * @return          The option character, '?' for an unrecognized option
 *                  or a missing argument (':' for a missing argument when
 *                  shortopts begins with ':'), or -1 when there are no more
 *                  options.
 */
int pj_getopt (int argc, char *const *argv, const char *shortopts);

/**
 * Like pj_getopt(), and also accepts long options, which start with two
 * dashes. A long option may be abbreviated, as long as the abbreviation
 * is unique.
 *
 * @param argc      The number of arguments, as given to main().
 * @param argv      The arguments, as given to main().
 * @param options   The option letters, as for pj_getopt().
 * @param longopts  The long options, terminated by an element whose name
 *                  is NULL.
 * @param longind   If not NULL, receives the index in longopts of the long
 *                  option found.
 *
 * @return          As pj_getopt(); for a long option, its val field, or 0
 *                  when its flag field is not NULL.
 */
int pj_getopt_long (int argc, char *const *argv, const char *options,
                        const struct pj_getopt_option *longopts, int *longind);

/**
 * Like pj_getopt_long(), and also accepts long options that start with a
 * single dash. An argument that starts with one dash is matched against
 * the long options first, then against the option letters.
 *
 * @param argc      The number of arguments, as given to main().
 * @param argv      The arguments, as given to main().
 * @param shortopts The option letters, as for pj_getopt().
 * @param longopts  The long options, as for pj_getopt_long().
 * @param longind   As for pj_getopt_long().
 *
 * @return          As pj_getopt_long().
 */
int pj_getopt_long_only (int argc, char *const *argv,
                             const char *shortopts,
                             const struct pj_getopt_option *longopts, int *longind);


#ifdef  __cplusplus
}
#endif

/**
 * @}
 */

#endif /* pj_getopt.h */

