#!/bin/sh
# cities-po.sh - DeskClock's own translations of the world-clock cities and the home time zones as po entries
# (msgid the English name of src/cities-data.h, msgstr the language's), for msgcat into po/<lang>.po.
#
#   tools/cities-po.sh DESKCLOCK/res > cities-it.po      (reads values/ and values-it/; LANG_DIR defaults to it)
#   tools/cities-po.sh DESKCLOCK/res es > cities-es.po
#
# A city is matched by its id (C1 ... C348), a home time zone by its place in the timezone_labels array.
set -eu
res=$1 lang=${2:-it}
exec perl -CSD -e '
use strict; use warnings;
sub slurp { local $/; open my $f, "<:utf8", $_[0] or die "$_[0]: $!"; my $t = <$f>; close $f; $t }
sub unq { my $s = shift; $s =~ s/^\s+|\s+$//g; $s =~ s/^"(.*)"$/$1/s; $s =~ s/\\(["\x27])/$1/g; $s }
sub cities {   # id -> name, "NAME:PHONETIC" cut to the name as tools/cities.py does
    my %c; my $t = slurp(shift);
    while ($t =~ m{<string name="(C\d+)">[^<]*?<xliff:g id="SEPARATOR">=</xliff:g>(.*?)<xliff:g id="TIMEZONE">}gsi) {
        my ($id, $n) = ($1, $2); $n =~ s/<[^>]*>//g; $n =~ s/:.*//s; $c{$id} = unq($n);
    }
    %c
}
sub labels {   # the timezone_labels array, in order
    my $t = slurp(shift);
    $t =~ m{<string-array name="timezone_labels"[^>]*>(.*?)</string-array>}s or die "no timezone_labels";
    my $a = $1; my @l;
    push @l, unq($1) while $a =~ m{<item>(.*?)</item>}gs;
    @l
}
sub esc { my $s = shift; $s =~ s/\\/\\\\/g; $s =~ s/"/\\"/g; $s }
my ($res, $lang) = @ARGV;
my %en = cities("$res/values/cities.xml"); my %tr = cities("$res/values-$lang/cities.xml");
my @en = labels("$res/values/strings.xml"); my @tr = labels("$res/values-$lang/strings.xml");
die "timezone_labels differ in length\n" unless @en == @tr;
my %po;
for my $id (keys %en) { $po{$en{$id}} = $tr{$id} if defined $tr{$id} && $tr{$id} ne $en{$id} }
for my $i (0 .. $#en) { $po{$en[$i]} = $tr[$i] if $tr[$i] ne $en[$i] }
print "msgid \"\"\nmsgstr \"\"\n\"Content-Type: text/plain; charset=UTF-8\\n\"\n";
print "\nmsgid \"", esc($_), "\"\nmsgstr \"", esc($po{$_}), "\"\n" for sort keys %po;
' "$res" "$lang"
