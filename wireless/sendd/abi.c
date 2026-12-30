/* GCC 13's Scrt1.o otherwise selects __libc_start_main@@GLIBC_2.34. */
typedef int (*entry)(int,char **,char **);
typedef void (*hook)(void);
extern int legacy_start(entry,int,char **,hook,hook,hook,void *);
__asm__(".symver legacy_start,__libc_start_main@GLIBC_2.17");
int __wrap___libc_start_main(entry main_fn,int n,char **v,hook init,hook fini,
                             hook rtld_fini,void *end) {
    return legacy_start(main_fn,n,v,init,fini,rtld_fini,end);
}
