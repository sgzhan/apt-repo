#!/usr/bin/python3
"""Keep the test vtable type-correct for the checked Bookworm VA-API headers."""
import re
from pathlib import Path
import sys
dest=Path(sys.argv[1])
s=Path('../tools/usr/include/va/va_backend.h').read_text()
s=s.split('struct VADriverVTable {',1)[1].split('};',1)[0]
s=re.sub(r'/\*.*?\*/','',s,flags=re.S)
found = re.findall(r'VAStatus\s*\(\*(va\w+)\)\s*\(([^;]*)\)\s*;',s)
implemented = set(re.findall(r'static VAStatus d_(va\w+)\s*\(',Path('va.c').read_text()))
if not 45 <= len(found) <= 70 or not implemented <= {name for name,_ in found}:
    raise ValueError(('vtable mismatch',len(found)))
with dest.open('w') as f:
    for name,args in found:
        if name not in implemented:
            print('static VAStatus d_'+name+'('+args+') {return VA_STATUS_ERROR_UNIMPLEMENTED;}',file=f)
    print('static void populate(struct VADriverVTable *v) {',file=f)
    for name,_ in found:
        print(f'    v->{name} = d_{name};',file=f)
    print('}',file=f)
