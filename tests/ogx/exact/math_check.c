/* Reads math_ref.c's output and compares balatroOGX's exact maths with it.
   Sets the x87 to 53-bit doubles first, as every game thread does. */
#include <stdio.h>
#include <string.h>
double b360_pow(double,double), b360_exp(double), b360_log(double), b360_log10(double), b360_sin(double), b360_cos(double);
int main(){ unsigned short cw=0x027F; __asm__ volatile("fldcw %0"::"m"(cw));
  int f; double a,b,r; long bad[6]={0},tot[6]={0};
  while(fread(&f,4,1,stdin)==1){fread(&a,8,1,stdin);fread(&b,8,1,stdin);fread(&r,8,1,stdin);
    double m = f==0?b360_pow(a,b):f==1?b360_exp(a):f==2?b360_log(a):f==3?b360_log10(a):f==4?b360_sin(a):b360_cos(a);
    tot[f]++; if(memcmp(&m,&r,8) && !(m!=m&&r!=r)) {bad[f]++; if(bad[f]<3) printf("f%d %.17g %.17g -> %.17g want %.17g\n",f,a,b,m,r);} }
  const char*n[]={"pow","exp","log","log10","sin","cos"}; for(int i=0;i<6;i++) printf("%s: %ld/%ld differ\n",n[i],bad[i],tot[i]); }
