/* port/shim/sigfix.c -- see sigfix.h.  Exports the C++-facing signatures of functions that the C layers
 * define differently (renamed X__c in the C sources). */
#undef systemtask
#undef initpsxcdrom
#undef loadfileatadr
#undef ioreader
#undef addsystemtask
#undef GAL_SortUsedRegionsByAddress
#undef cdromdirectoryentry
#undef decrunch

typedef int (*SYSTEM_TASK_CALLBACK)(int argument, int elapsed);

extern int systemtask__c(int);
extern int initpsxcdrom__c(void);
extern void *loadfileatadr__c(char *, void *);
extern int ioreader__c(void);
extern void addsystemtask__c(SYSTEM_TASK_CALLBACK, int, int);
extern int GAL_SortUsedRegionsByAddress__c(unsigned long);
extern void cdromdirectoryentry__c(char *, int *, int *);
extern int decrunch__c(unsigned char *, const unsigned char *, int);

extern void PSX_IrqPoll(void);
void systemtask(int argument) { systemtask__c(argument); }
void initpsxcdrom(void) { initpsxcdrom__c(); }
void loadfileatadr(char *name, unsigned char *address) { loadfileatadr__c(name, address); }
void GAL_SortUsedRegionsByAddress(unsigned long type) { GAL_SortUsedRegionsByAddress__c(type); }
int cdromdirectoryentry(char *name, int *sector, int *size) { cdromdirectoryentry__c(name, sector, size); return 0; }
void decrunch(unsigned char *out, const unsigned char *packed, int packedLen) { decrunch__c(out, packed, packedLen); }

/* ioreader: the C++ registers `void ioreader(int)` with addsystemtask, but the system task scheduler calls
 * callbacks as int (*)(int, int).  ioreader keeps the C++ type; addsystemtask maps it to an adapter. */
void ioreader(int argument) { (void)argument; ioreader__c(); }
static int ioreader_adapter(int argument, int elapsed) { (void)argument; (void)elapsed; ioreader__c(); return 0; }

void addsystemtask(void (*task)(int), int period, int delay)
{
    if ((void *)task == (void *)ioreader)
        addsystemtask__c(ioreader_adapter, period, delay);
    else
        addsystemtask__c((SYSTEM_TASK_CALLBACK)task, period, delay);   /* unknown C++ callback: best effort */
}
