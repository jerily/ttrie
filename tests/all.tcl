package require tcltest 2
package require -exact ttrie 0.4.0
namespace import ::tcltest::test
::tcltest::testConstraint tcl9 [package vsatisfies [info patchlevel] 9]
::tcltest::testConstraint tcl8 [package vsatisfies [info patchlevel] 8]

test search-1 {All distances and deterministic ties; duplicates are idempotent} -body {
    set trie [::ttrie::create names {tk tclx tcl tcl abc tcl-tk}]
    set result [$trie search tcl]
    $trie destroy
    set result
} -result {{name tcl distance 0} {name tclx distance 1} {name tk distance 2}}

test search-2 {Punctuation and case are preserved; exact-only and empty results} -body {
    set trie [::ttrie::create names {a-c a_c a.c a+c TCL tcl}]
    set result [list [$trie search a_c 0] [$trie search TCL 0] [$trie search unknown] [$trie contains a]]
    $trie destroy
    set result
} -result {{{name a_c distance 0}} {{name TCL distance 0}} {} 0}

test lifecycle-1 {Namespaces, renaming, insertion and interpreter cleanup} -body {
    set result [namespace eval sample {
        set trie [::ttrie::create index]
        $trie insert demo
        rename $trie renamed
        set result [renamed contains demo]
        renamed destroy
        set result
    }]
    namespace delete sample
    interp create child
    child eval [list set auto_path $auto_path]
    child eval {package require ttrie; ::ttrie::create names {a b c}}
    interp delete child
    set result
} -result 1

test validation-1 {Reject invalid inputs without replacing existing commands} -body {
    ::ttrie::create names {abc}
    set result {}
    foreach command [list {::ttrie::create names} {::ttrie::create bad {ok {}}} \
        [list names insert [string repeat a 256]] [list names insert "a\u0000b"] \
        {names search {}} {names search a -1} {names search a 3} {names search a nope} \
        {names search} {names insert a b} {names destroy extra} {names count} {names remove a b} \
        {names rename abc} {names rename abc {}} {names rename abc x y}] {
        lappend result [catch $command]
    }
    lappend result [names contains abc] [expr {![llength [info commands bad]]}]
    names destroy
    lsort -unique $result
} -result 1

# Independent full-matrix reference checks the pruned trie on every short word.
proc words {prefix depth} {
    set result {}
    if {$prefix ne {}} {lappend result $prefix}
    if {$depth > 0} {
        foreach c {a b c} {lappend result {*}[words $prefix$c [expr {$depth - 1}]]}
    }
    return $result
}
proc distance {a b} {
    for {set i 0} {$i <= [string length $a]} {incr i} {set matrix($i,0) $i}
    for {set j 0} {$j <= [string length $b]} {incr j} {set matrix(0,$j) $j}
    for {set i 1} {$i <= [string length $a]} {incr i} {
        for {set j 1} {$j <= [string length $b]} {incr j} {
            set before_i [expr {$i - 1}]
            set before_j [expr {$j - 1}]
            set cost [expr {[string index $a $before_i] ne [string index $b $before_j]}]
            set matrix($i,$j) [expr {min($matrix($before_i,$j)+1, $matrix($i,$before_j)+1, $matrix($before_i,$before_j)+$cost)}]
        }
    }
    return $matrix([string length $a],[string length $b])
}
test reference-1 {Exhaustive insertions, deletions, substitutions and pruning} -body {
    set keys [lsort [words {} 3]]
    ::ttrie::create original [lreverse $keys]
    ::ttrie::load names [original serialize]
    original destroy
    foreach query [words {} 4] {
        foreach limit {0 1 2} {
            set expected {}
            foreach key $keys {
                set d [distance $key $query]
                if {$d <= $limit} {lappend expected [list name $key distance $d]}
            }
            set expected [lsort -integer -index 3 $expected]
            if {[names search $query $limit] ne $expected} {error "Mismatch: $query/$limit"}
        }
    }
    names destroy
    return ok
} -result ok

test search-unit-1 {Byte default and explicit code-point distance} -constraints tcl9 -body {
    ::ttrie::create bytes {café}
    ::ttrie::create -unit codepoint names {café}
    list [bytes search cafe 1] [catch {names search cafe 1 -unit byte}] \
        [names search cafe 1] [names search café 0 -unit codepoint]
} -cleanup {names destroy; bytes destroy} -result {{} 1 {{name café distance 1}} {{name café distance 0}}}

test search-unit-2 {Unicode distances and ordering across both snapshot formats} -constraints tcl9 -body {
    set keys [lsort [list e é "e\u0301" 中 中文 😀 😁 a😀 😀a "\U0010ffff"]]
    foreach options {{} {-counted}} {
        ::ttrie::create -unit codepoint {*}$options original [concat [lreverse $keys] é]
        ::ttrie::load names [original serialize]
        original destroy
        foreach query [concat $keys [list "😀\u0301" a中]] {
            set expected {}
            foreach key $keys {
                set d [distance $key $query]
                if {$d <= 2} {lappend expected [list name $key distance $d]}
            }
            if {[names search $query] ne [lsort -integer -index 3 $expected]} {
                error "unexpected matches for $query"
            }
        }
        names destroy
    }
    return ok
} -cleanup {catch {names destroy}; catch {original destroy}} -result ok

test scalar-snapshot {V2 stores one node per scalar and preserves counted mutations} -constraints tcl9 -body {
    ::ttrie::create -counted -unit codepoint names {😀 😀 😀é}
    set bytes [names serialize]
    ::ttrie::load copy $bytes
    copy rename 😀 中
    copy remove 😀
    copy insert 中
    list [binary encode hex $bytes] [copy count 😀] [copy count 中] [copy contains 😀é] [copy search 中 0]
} -cleanup {names destroy; copy destroy} -result {545452494500020200000002010001f6000000000202000000e900000001 0 2 1 {{name 中 distance 0}}}

test scalar-invalid {Malformed v2 scalars, counts, flags and oversized UTF-8 paths are rejected} -constraints tcl9 -body {
    set long {}
    for {set i 1} {$i <= 64} {incr i} {append long [format %02x $i]0001f60001}
    foreach hex [list 545452494500020100000001010000d80001 545452494500020100000001010011000001 \
        545452494500020100000001010000006102 545452494500020300000000 545452494500020100000040$long] {
        if {![catch {::ttrie::load bad [binary decode hex $hex]}]} {error "accepted invalid snapshot"}
    }
    ::ttrie::create -unit codepoint names {ok}
    list [catch {names rename ok [format %c 0xd800]}] [names contains ok] [info commands ::ttrie::create_counted]
} -cleanup {names destroy} -result {1 1 {}}

test search-unit-4 {Accept -unit as a query and reject invalid options} -constraints tcl9 -body {
    ::ttrie::create -unit codepoint names {-unit}
    list [names search -unit 0 -unit codepoint] [catch {names search a -unit code}] \
        [catch {names search a 1 -units byte}] [catch {names search a 3 -unit codepoint}]
} -cleanup {names destroy} -result {{{name -unit distance 0}} 1 1 1}

test search-unit-8.6 {Tcl 8.6 retains the byte search signature} -constraints tcl8 -body {
    ::ttrie::create names {café}
    list [names search cafe 1] [catch {names search cafe 1 -unit codepoint}]
} -cleanup {names destroy} -result {{} 1}

test snapshot-1 {Portable format has deterministic bytes} -body {
    ::ttrie::create original {a}
    set hex [binary encode hex [original serialize]]
    original destroy
    set hex
} -result 545452494500010000000001016101

test snapshot-2 {Binary file round trip preserves searches and survives producer destruction} -body {
    ::ttrie::create original {tcl tk tclx a.c café}
    set expected {}
    foreach query {tcl web encrytion café unknown} {lappend expected [original search $query]}
    set bytes [original serialize]
    original destroy
    set channel [open [file join $::tcltest::temporaryDirectory index.bin] wb]
    puts -nonewline $channel $bytes
    close $channel
    set channel [open [file join $::tcltest::temporaryDirectory index.bin] rb]
    set restored [::ttrie::load restored [read $channel]]
    close $channel
    file delete [file join $::tcltest::temporaryDirectory index.bin]
    set actual {}
    foreach query {tcl web encrytion café unknown} {lappend actual [$restored search $query]}
    set result [list [expr {$expected eq $actual}] [expr {$bytes eq [$restored serialize]}]]
    $restored destroy
    set result
} -result {1 1}

test snapshot-3 {Invalid data and command collisions do not publish or replace commands} -body {
    ::ttrie::create original {a}
    set bytes [original serialize]
    set rejected {}
    foreach invalid [list {} [string range $bytes 0 5] [string range $bytes 0 end-1] \
            [string replace $bytes 6 6 [binary format c 3]] $bytes\x00] {
        lappend rejected [catch {::ttrie::load bad $invalid}]
    }
    lappend rejected [catch {::ttrie::load original $bytes}] \
        [catch {original serialize extra}] [expr {[info commands bad] eq {}}]
    original destroy
    lsort -unique $rejected
} -result 1

test snapshot-4 {Empty indexes round trip} -body {
    ::ttrie::create original {}
    ::ttrie::load restored [original serialize]
    set result [restored search web]
    original destroy
    restored destroy
    set result
} -result {}

test snapshot-5 {Loaded tries support further insertion} -body {
    ::ttrie::create original {abc}
    ::ttrie::load restored [original serialize]
    restored insert abd
    set result [list [restored contains abc] [restored contains abd] [original contains abd]]
    original destroy
    restored destroy
    set result
} -result {1 1 0}

test snapshot-legacy {A v1 export retains set semantics and identical bytes} -body {
    set bytes [binary decode hex 545452494500010000000003016101026201017a01]
    ::ttrie::load names $bytes
    names insert a
    set result [list [names count a] [expr {[names serialize] eq $bytes}]]
    names rename a z
    lappend result [names count z] [names count ab] [names count a]
} -cleanup {names destroy} -result {1 1 1 1 0}

test counted-1 {Each occurrence survives export and search returns each key once} -body {
    ::ttrie::create -counted names {atlas atlas {atlas maps} orion}
    ::ttrie::load copy [names serialize]
    set result [list [copy count atlas] [copy search atles 1]]
    copy rename atlas orion
    lappend result [copy count atlas] [copy count orion]
    copy remove atlas
    lappend result [copy contains atlas] [copy count {atlas maps}]
    lappend result [catch {copy remove atlas}] [catch {copy rename missing new}]
    copy insert orion
    lappend result [copy count orion]
} -cleanup {names destroy; copy destroy} -result {2 {{name atlas distance 1}} 1 2 0 1 1 1 3}

test counted-2 {Removing the last occurrence prunes its branch and preserves counted mode} -body {
    ::ttrie::create -counted names {a a ab b}
    set result [list [binary encode hex [names serialize]]]
    foreach key {a ab a b} {names remove $key}
    lappend result [binary encode hex [names serialize]]
    ::ttrie::load copy [names serialize]
    copy insert b
    copy insert b
    lappend result [copy count b]
} -cleanup {names destroy; copy destroy} -result [list \
    545452494500020000000003016100000002026200000001016200000001 545452494500020000000000 2]

test counted-invalid {Reject malformed v2 records before installing the command} -body {
    set header 545452494500020000000002
    foreach records {
        016100000001
        016100000001036200000001
        016100000001016100000001
        016100000001010000000001
    } {
        if {![catch {::ttrie::load bad [binary decode hex $header$records]}]} {
            error "accepted invalid records"
        }
    }
    info commands bad
} -result {}

test snapshot-boundary {Maximum input length survives serialization} -body {
    set value [string repeat a 255]
    ::ttrie::create original [list $value]
    ::ttrie::load restored [original serialize]
    set result [restored contains $value]
    original destroy
    restored destroy
    set result
} -result 1

set failed $::tcltest::numTests(Failed)
::tcltest::cleanupTests
exit [expr {$failed != 0}]
