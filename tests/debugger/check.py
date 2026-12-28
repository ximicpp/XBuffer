"""What gdb, lldb and cdb show for tests/debugger/program.cpp.
Runs inside gdb and lldb, after contrib/debugger's script for it, and starts cdb:
    gdb  -nx -batch -x xbuffer_gdb.py -x check.py program
    lldb -x -b -o "command script import xbuffer_lldb.py" -o "command script import check.py" program
    python check.py cdb.exe xbuffer.natvis program.exe
Prints "debugger display: passed" as its last line (tests/debugger/CMakeLists.txt)."""
import os
import re
import subprocess
import sys

ITEMS = '{{id = 10, name = "sword"}, {id = 0, name = "a shield with a longer name"}}'
ITEMS_L = '''size=2 {
  [0] = (id = 10, name = "sword")
  [1] = (id = 0, name = "a shield with a longer name")
}'''
UNITS = '{[7] = {id = 0, name = "seven"}, [8] = {id = 80, name = ""}, [9] = {id = 90, name = ""}}'
# (step, expression, gdb, lldb, cdb). A text that starts with "..." is only
# contained in the output; the parts of a cdb text around " ... " appear in
# that order.
CASES = [
    (1, 'w.name', '"a name that is long enough"', '"a name that is long enough"', '"a name that is long enough"'),
    (1, 'w.items', 'XVector of size 2 = ' + ITEMS, ITEMS_L,
     'size=2 ... [0] ... id : 10 ... name : "sword" ... [1] ... name : "a shield with a longer name"'),
    (1, 'w.units', 'XMap of size 3 = ' + UNITS, '...second = (id = 0, name = "seven")',
     'size=3 ... [0] : [7] = ... name : "seven" ... [1] : [8] = ... id : 80 ... [2] : [9] = ... id : 90'),
    (1, 'w.extra.by_name', 'XMap of size 2 = {["one"] = XVector of size 1 = {11}, ["two"] = XVector of size 2 = {21, 22}}',
     '...first = "two"\n    second = size=2 {\n      [0] = 21\n      [1] = 22\n',
     'size=2 ... first : "one" ... second : size=1 ... first : "two" ... second : size=2'),
    (1, 'w.extra.numbers', 'XMap of size 2 = {[1] = 1.5, [3] = 3.5}',
     'size=2 {\n  [0] = (first = 1, second = 1.5)\n  [1] = (first = 3, second = 3.5)\n}',
     'size=2 ... [0] : [0x1] = 1.5 ... [1] : [0x3] = 3.5'),
    (1, 'w.extra.present', 'XOptional = {value = "here"}', '{\n  value = "here"\n}', '"here"'),
    (1, 'w.extra.absent', 'XOptional, empty', 'empty', 'empty'),
    (1, 'w.extra.inline_text', '"ten bytes!"', '"ten bytes!"', '"ten bytes!"'),
    (1, 'w.extra.long_text', "'x' <repeats 200 times>...", '"' + 'x' * 1000 + '"', '"xxxxxxxx'),
    (1, 'w.extra.no_text', '""', '""', '""'),
    (1, 'w.extra.many', '...XVector of size 1000 = {0, 1, 2, 3, ', '...size=1000 {\n  [0] = 0\n  [1] = 1\n',
     'size=1000 ... [0] : 0 ... [9] : 9'),
    (1, 'buffer', '...XBuffer, 5936 bytes = {root = {id = 1, name = "a name that is long enough", ',
     '...5936 bytes {\n  root = {\n    id = 1\n    name = "a name that is long enough"\n',
     '5936 bytes ... root ... id : 1 ... name : "a name that is long enough" ... items : size=2'),
    (1, 'none', 'XBuffer, empty', 'empty', 'empty'),
    (1, 's_word', '<corrupt: word 0x4, size 1000>', '<corrupt: word 0x4, size 1000>', 'corrupt: word 0x4, size 1000'),
    (1, 's_inline', '<corrupt: inline size 11>', '<corrupt: inline size 11>', 'corrupt: inline size 11'),
    (1, 's_nowhere', '...Cannot access memory', '...<no memory at ', 'size=100, not readable'),
    (1, 'v_size', 'XVector <corrupt: word 0x41, size 2147483632>', '<corrupt: word 0x41, size 2147483632>',
     'size=2147483632'),
    (1, 'v_inline', 'XVector <corrupt: word 0x6, size 0>', '<corrupt: word 0x6, size 0>', 'corrupt: word 0x6, size 0'),
    (1, 'v_nowhere', '...XVector of size 100 = {<Cannot access memory', '...name = <no memory at ',
     'size=100 ... Unable to read memory'),
    (2, 'buffer', '...XBuffer, 176 bytes = {root = {id = 0, name = "", ', '...176 bytes {\n  root = {\n    id = 0\n',
     '176 bytes ... root ... id : 0'),
]


def report(outcomes):
    """Compares (case, text or None when it matched, expected) and prints the verdict."""
    failed = [(case, got, want) for case, got, want in outcomes if got is not None]
    for case, got, want in failed:
        print('FAIL step %d: %s\n  want %s\n  got  %s' % (case[0], case[1], want, got[:400]))
    print('debugger display: %s' % ('%d of %d FAILED' % (len(failed), len(CASES)) if failed else 'passed'))


def check(show, resume, which):
    """show(expression) -> text; resume() runs to the next stop() and says whether it got there."""
    outcomes, step = [], 0
    for case in CASES:
        while step < case[0]:
            if not resume():
                return print('debugger display: cannot run the program')
            step += 1
        got, want = show(case[1]), case[which]
        good = want[3:] in got if want.startswith('...') else want == got
        outcomes.append((case, None if good else got, want))
    report(outcomes)


def in_gdb():
    for command in ('pagination off', 'confirm off', 'width 0', 'print address off', 'debuginfod enabled off'):
        gdb.execute('set ' + command, to_string=True)
    gdb.execute('break stop', to_string=True)

    def resume():
        try:
            gdb.execute('continue' if gdb.selected_inferior().pid else 'run', to_string=True)
            gdb.execute('up', to_string=True)
        except gdb.error as error:
            print(error)
            return False
        return True

    def show(expression):
        try:
            text = gdb.execute('print ' + expression, to_string=True)
        except gdb.error as error:
            text = '$0 = %s' % error
        return re.sub(r'^(\$\d+ = )?(\(const [^)]*&\) )?(@0x[0-9a-f]+: )?', '', text.strip())

    check(show, resume, 2)
    if gdb.selected_inferior().pid:
        gdb.execute('kill')


def in_lldb(debugger):
    debugger.SetAsync(False)
    target = debugger.GetSelectedTarget()
    target.BreakpointCreateByName('stop')

    def resume():
        if target.GetProcess().IsValid():
            target.GetProcess().Continue()
        else:
            target.LaunchSimple(None, None, None)
        return target.GetProcess().GetState() == lldb.eStateStopped

    def show(expression):
        # The frame that called stop(): the command's own context is the one
        # this script was imported in.
        frame = target.GetProcess().GetSelectedThread().GetFrameAtIndex(1)
        result = lldb.SBCommandReturnObject()
        debugger.GetCommandInterpreter().HandleCommand(
            'frame variable ' + expression, lldb.SBExecutionContext(frame), result)
        text = ((result.GetOutput() or '') + (result.GetError() or '')).partition('\n*** ')[0].strip()
        return re.sub(r'^\(.*?\) %s = (0x[0-9a-f]+ )?' % re.escape(expression), '', text)

    check(show, resume, 3)
    target.GetProcess().Kill()


def in_cdb(cdb, natvis, program):
    lines, step = ['.nvload ' + os.path.normpath(natvis), 'bm *!stop'], 0   # cdb takes no "/" in a path
    for i, case in enumerate(CASES):
        while step < case[0]:
            lines, step = lines + ['g', '.frame 1'], step + 1
        lines.append('.echo <%d>;dx -r3 %s;.echo </%d>' % (i, case[1], i))
    # On its input: a command file ends at the first "g".
    out = subprocess.run([cdb, program], input='\n'.join(lines + ['q', '']), encoding='utf-8', errors='replace',
                         stdout=subprocess.PIPE).stdout
    outcomes = []
    for i, case in enumerate(CASES):
        got = ' '.join(out.partition('<%d>\n' % i)[2].partition('</%d>' % i)[0].split())
        want = '.*'.join(re.escape(part) for part in (case[1] + ' : ' + case[4]).split(' ... '))
        outcomes.append((case, None if re.match(want, got) else got or out[-2000:], case[4]))
    report(outcomes)


if sys.argv[0].endswith('check.py') and len(sys.argv) == 4:
    in_cdb(*sys.argv[1:])
    sys.exit()
try:
    import gdb
except ImportError:
    import lldb

    def __lldb_init_module(debugger, _):
        in_lldb(debugger)
else:
    in_gdb()
