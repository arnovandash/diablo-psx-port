/* port/shim/sigfix.h -- ABI adapters between the C layers and the game C++.
 *
 * wasm32 has typed functions: a symbol referenced with one signature and defined with another is a link
 * time "function signature mismatch" and the linker replaces every use with a stub that traps.  The
 * decompiled C++ declares some EA/GLIB functions with a different return type or arity than the C
 * reconstruction defines them with (on MIPS the difference was invisible).  Rather than editing every
 * definition, the C side is renamed X -> X__c in all C translation units (this header is pulled in by
 * port/include/port_c.h) and port/shim/sigfix.c exports X with the signature the C++ uses.
 * Detected with tools/wasm_sigcheck.py; re-run it after any change to either side. */
#ifndef PORT_SIGFIX_H
#define PORT_SIGFIX_H

#define systemtask                  systemtask__c                  /* C++: void (int)                  */
#define initpsxcdrom                initpsxcdrom__c                /* C++: void (void)                 */
#define loadfileatadr               loadfileatadr__c               /* C++: void (char *, uchar *)      */
#define ioreader                    ioreader__c                    /* C++: void (int)                  */
#define addsystemtask               addsystemtask__c               /* C++ passes void (*)(int)         */
#define GAL_SortUsedRegionsByAddress GAL_SortUsedRegionsByAddress__c /* C++: void (ulong)               */
#define cdromdirectoryentry         cdromdirectoryentry__c         /* C++: int (char *, long *, long *) */
#define decrunch                    decrunch__c                    /* C++: void (...) ; C returns status */

#endif
