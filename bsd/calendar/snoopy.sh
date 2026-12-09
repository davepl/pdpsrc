#!/bin/sh
# snoopycal.sh - output old-school ASCII art Snoopy calendar
#   scruss, 2021-11
#
# optional argument: year
#   otherwise, chooses one for you
#
# requires: cal
#
# Original "WW1 Fighter Pilot" Snoopy ASCII art from
#   "SNOOPY.BA" for the DEC PDP-8, written by Mr Kay R. Fisher of DEC
#   some time before July 1973. (It's referred to in the first printing
#   of the "101 Basic Computer Games" book, which was published in 1973.)
#
# This copy keeps to what the Bourne shell of 2.11BSD understands, and
# still runs under a current sh: `command` and expr in place of $(command)
# and $((sum)), a search of PATH in place of "command -v", the plain
# output of date in place of "date +%Y", tr for the form feed.  The year
# is drawn here and not by banner: the only banner 2.11BSD has is
# /usr/games/banner, which prints sideways down the page.

# the year asked for, if any; set, below, replaces the arguments
arg=$1

# check that we have the right tools
for exe in cal
do
    found=
    for dir in `echo "$PATH" | tr ':' ' '`
    do
	if
	    [ -f $dir/$exe ]
	then
	    found=$dir/$exe
	fi
    done
    if
	[ ! -n "$found" ]
    then
	echo '###' $exe "command not found, exiting."
	exit 1
    fi
done

# pick a default year: date prints "Mon Dec  7 11:41:59 PST 2026",
# the month second and the year last
set x `LC_ALL=C date`
month=$3
for word
do
    year=$word
done
case $month in
Jul|Aug|Sep|Oct|Nov|Dec)
    year=`expr $year + 1`
    ;;
esac
# but use $1 if specified and it's sensible
if
    [ -n "$arg" ]
then
    if
	[ "$arg" -gt 1899 ]
    then
	year=$arg
    fi
fi

echo ''
echo ''
echo ''
echo ''
echo ''
echo ''
echo '                          XXXX'
echo '                         X    XX'
echo '                        X  ***  X                XXXXX'
echo '                       X  *****  X            XXX     XX'
echo '                    XXXX ******* XXX      XXXX          XX'
echo '                  XX   X ******  XXXXXXXXX                XX XXX'
echo '                XX      X ****  X                           X** X'
echo '               X        XX    XX     X                      X***X'
echo '              X         //XXXX       X                      XXXX'
echo '             X         //   X                             XX'
echo '            X         //    X          XXXXXXXXXXXXXXXXXX/'
echo '            X     XXX//    X          X'
echo '            X    X   X     X         X'
echo '            X    X    X    X        X'
echo '             X   X    X    X        X                    XX'
echo '             X    X   X    X        X                 XXX  XX'
echo '              X    XXX      X        X               X  X X  X'
echo '              X             X         X              XX X  XXXX'
echo '               X             X         XXXXXXXX!     XX   XX  X'
echo '                XX            XX              X     X    X  XX'
echo '                  XX            XXXX   XXXXXX/     X     XXXX'
echo '                    XXX             XX***         X     X'
echo '                       XXXXXXXXXXXXX *   *       X     X'
echo '                                    *---* X     X     X'
echo '                                   *-* *   XXX X     X'
echo '                                   *- *       XXX   X'
echo '                                  *- *X          XXX'
echo '                                  *- *X  X          XXX'
echo '                                 *- *X    X            XX'
echo '                                 *- *XX    X             X'
echo '                                *  *X* X    X             X'
echo '                                *  *X * X    X             X'
echo '                               *  * X**  X   XXXX          X'
echo '                               *  * X**  XX     X          X'
echo '                              *  ** X** X     XX          X'
echo '                              *  **  X*  XXX   X         X'
echo '                             *  **    XX   XXXX       XXX'
echo '                            *  * *      XXXX      X     X'
echo '                           *   * *          X     X     X'
echo '             =======*******   * *           X     X      XXXXXXXX!'
echo '                    *         * *      /XXXXX      XXXXXXXX!      )'
echo '               =====**********  *     X                     )  !  )'
echo '                 ====*         *     X               !  !   )XXXXX'
echo '            =========**********       XXXXXXXXXXXXXXXXXXXXXX'
echo ''
echo ''
echo ''
echo '                          CURSE  YOU  RED  BARON  ! !'
# new page - an old echo prints \f as it stands, so tr makes the form feed
echo '' | tr '\012' '\014'
echo ''
echo ''
echo ''
echo ''
echo ''
echo ''
echo ''
# the year in figures seven lines high.  Each line below holds that line
# of 0 to 9, eight columns to a figure; the | only keeps an editor from
# trimming the blanks that end a line.
awk '
NR <= 7 { row[NR] = $0 }
END {
	for (r = 1; r <= 7; r++) {
		line = "                        "
		for (i = 1; i <= length(year); i++)
			line = line substr(row[r], substr(year, i, 1) * 8 + 1, 8)
		while (substr(line, length(line), 1) == " ")
			line = substr(line, 1, length(line) - 1)
		print line
	}
}' year=$year - <<EOF
  ###      #     #####   #####  #       #######  #####  #######  #####   #####  |
 #   #    ##    #     # #     # #    #  #       #     # #    #  #     # #     # |
#     #  # #          #       # #    #  #       #           #   #     # #     # |
#     #    #     #####   #####  ####### ######  ######     #     #####   ###### |
#     #    #    #             #      #        # #     #   #     #     #       # |
 #   #     #    #       #     #      #  #     # #     #   #     #     # #     # |
  ###    #####  #######  #####       #   #####   #####    #      #####   #####  |
EOF
echo ''
echo ''
echo ''
cal $year |\
    grep -v "$year" |\
    tr '[a-z]' '[A-Z]' |\
    sed 's/  *$//;s/^/        /;s/^  *$//;'
