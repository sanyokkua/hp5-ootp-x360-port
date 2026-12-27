// SPDX-License-Identifier: MIT
// Writes the unpacked image, its sections and its imports (thunk and variable addresses) as plain files.
#include <image.h>
#include <file.h>
#include <xex.h>
#include <cstdio>
#include <set>
#include <string>
#include <vector>
int main(int c,char**v){
  auto f=LoadFile(v[1]); std::string o=v[2];
  auto im=Image::ParseImage(f.data(),f.size());
  FILE*b=fopen((o+"/image.bin").c_str(),"wb"); if(fwrite(im.data.get(),1,im.size,b)!=im.size||fclose(b)) return 1;
  FILE*t=fopen((o+"/sections.txt").c_str(),"w");
  fprintf(t,"base %zX size %X entry %zX\n",im.base,im.size,im.entry_point);
  for(auto&s:im.sections) fprintf(t,"%-10s %08zX %08zX flags %d\n",s.name.c_str(),s.base,s.base+s.size,s.flags);
  fclose(t);
  t=fopen((o+"/imports.txt").c_str(),"w");
  // A kernel function has a word and a thunk, a kernel variable only a word.
  std::set<std::string> functions;
  for(auto&s:im.symbols) if(s.type==Symbol_Function) functions.insert(s.name);
  for(auto&s:im.symbols) if(s.type==Symbol_Function||!functions.count(s.name)) fprintf(t,"%08zX %s%s\n",(size_t)s.address,s.type==Symbol_Function?"":"variable ",s.name.c_str());
  fclose(t);
}
