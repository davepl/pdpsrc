/* Plan dependencies first, then read the fixed-length records backwards.
 * The installed set and removal plan stay on disk, under the package lock. */
#include <stdio.h>
#include <string.h>
#include "pkg.h"

static int
selected(name, argc, argv)
char *name, **argv;
int argc;
{
    int i;
    for (i=0; i<argc; i++)
        if (pmatch(argv[i],name)) return 1;
    return 0;
}

static int
planned(fp, name)
FILE *fp;
char *name;
{
    char record[64];
    rewind(fp);
    while (fread(record,sizeof(record),1,fp)==1)
        if (!strcmp(record,name)) return 1;
    return ferror(fp) ? -1 : 0;
}

static int
readname(fp,name)
FILE *fp;
char *name;
{
    char *end;
    if (!fgets(name,65,fp)) return ferror(fp) ? -1 : 0;
    end=strchr(name,'\n');
    if (!end) return -1;
    *end=0;
    return 1;
}

static int
rplan(names,order,argc,argv)
FILE *names,*order;
int argc;
char **argv;
{
    char name[65], rec[64], deps[256], *dep,*next;
    int i,n,found,wanted,ready,seen,progress,pending;
    long pos;
    for (i=0; i<argc; i++) {
        found=0;
        rewind(names);
        while ((n=readname(names,name))==1) {
            if (!pmatch(argv[i],name)) continue;
            found=1;
            if (isglob(argv[i])) printf("Matched %s: %s\n",argv[i],name);
        }
        if (n<0) return -1;
        if (!found) {
            fprintf(stderr,"dpak: no installed package matches %s\n",argv[i]);
            return -1;
        }
    }
    /* Check unselected dependents on the first pass, before any removal. */
    do {
        pending=progress=0;
        rewind(names);
        while ((n=readname(names,name))==1) {
            wanted=selected(name,argc,argv);
            if (wanted) {
                seen=planned(order,name);
                if (seen<0) return -1;
                if (seen) continue;
            }
            if (pkg_deps(name,deps)) return -1;
            ready=1;
            for (dep=deps; dep && *dep; dep=next) {
                next=strchr(dep,',');
                if (next) *next++=0;
                if (!strcmp(dep,"-") || !strcmp(dep,"dpak") || !selected(dep,argc,argv)) continue;
                if (!wanted) {
                    fprintf(stderr,"dpak: %s is required by installed package %s\n",dep,name);
                    return -1;
                }
                seen=planned(order,dep);
                if (seen<0) return -1;
                if (!seen) ready=0;
            }
            if (!wanted) continue;
            if (!ready) { pending=1; continue; }
            if (pkg_verify(name)) return -1;
            memset(rec,0,sizeof(rec));
            strcpy(rec,name);
            if (fseek(order,0L,2) || fwrite(rec,sizeof(rec),1,order)!=1 ||
                fflush(order)) return -1;
            progress=1;
        }
        if (n<0) return -1;
        if (pending && !progress) {
            fputs("dpak: unresolved installed dependencies\n",stderr);
            return -1;
        }
    } while (pending);
    if (fseek(order,0L,2) || (pos=ftell(order))<0) return -1;
    while (pos>0) {
        pos-=sizeof(rec);
        if (fseek(order,pos,0) || fread(rec,sizeof(rec),1,order)!=1 ||
            pkg_remove(rec)) return -1;
        printf("Removed %s\n",rec);
    }
    return 0;
}

int
rmset(namespath,planpath,argc,argv)
char *namespath,*planpath,**argv;
int argc;
{
    FILE *names,*order;
    int rc=-1;
    names=fopen(namespath,"w+");
    if (!names) { perror(namespath); return -1; }
    order=fopen(planpath,"w+");
    if (!order) perror(planpath);
    else {
        if (!pkg_names(names) && !fflush(names))
            rc=rplan(names,order,argc,argv);
        fclose(order);
    }
    fclose(names);
    return rc;
}
