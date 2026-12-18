from pathlib import Path
import build,subprocess
folder=Path(__file__).resolve().parent
src=Path('D3D12RenderBackend/private/DescriptorManagment/GPUDescriptorHeap.cpp').read_text('utf8')
body=src[src.index('void DescriptorHeapAllocator::FreeDescriptors'):]
body=body[:body.index('\n\t}')+3]
cpp=r'''
#include <list>
#include <limits>
#include <vector>
#include <random>
#include <cassert>
#include <CASTL/CARange.h>
struct DescriptorHeapAllocator {
 std::list<castl::range<uint32_t>> m_FreeList;
 void FreeDescriptors(castl::range<uint32_t> range);
};
'''+body+r'''
int main() {
 std::mt19937 gen{7142};
 for (int i=0;i<1024;++i) {
  DescriptorHeapAllocator heap;
  bool used[256]={};
  uint32_t order[256];
  for (unsigned k=0;k<256;++k) order[k]=k;
  std::shuffle(order,order+256,gen);
  for(auto x: order) {
   heap.FreeDescriptors({x,x+1});used[x]=true;
   bool got[256]={};
   for(auto &r:heap.m_FreeList) for(auto k=r.head();k<r.tail();++k) {
     assert(k<256&&!got[k]);got[k]=true;
   }
   assert(std::equal(got,got+256,used));
  }
  assert(heap.m_FreeList.size()==1);
 }
}
'''
(folder/'descriptor.cpp').write_text(cpp,'utf8')
build.run_msvc(f'cl /nologo /EHsc /std:c++20 /O2 /I CACore/header /Fo{folder}/descriptor.obj /Fe{folder}/descriptor.exe {folder}/descriptor.cpp')
subprocess.run([folder/'descriptor.exe'],check=True)
print("1024 x 256 exact free sets passed")
