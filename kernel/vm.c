#include "param.h"
#include "types.h"
#include "memlayout.h"
#include "elf.h"
#include "riscv.h"
#include "defs.h"
#include "fs.h"
//#include "proc.h"  头文件互相包含，搞了一个晚上？？

#define SSTATUS_SUM 1L << 18
/*
 * the kernel's page table.
 */
pagetable_t kernel_pagetable;

extern char etext[];  // kernel.ld sets this to end of kernel code.

extern char trampoline[];  // trampoline.S

/*
 * create a direct-map page table for the kernel.
 */
void kvminit() {
  kernel_pagetable = (pagetable_t)kalloc();
  memset(kernel_pagetable, 0, PGSIZE);

  // uart registers
  kvmmap(UART0, UART0, PGSIZE, PTE_R | PTE_W);

  // virtio mmio disk interface
  kvmmap(VIRTIO0, VIRTIO0, PGSIZE, PTE_R | PTE_W);

  // CLINT
  kvmmap(CLINT, CLINT, 0x10000, PTE_R | PTE_W);

  // PLIC
  kvmmap(PLIC, PLIC, 0x400000, PTE_R | PTE_W);

  // map kernel text executable and read-only.
  kvmmap(KERNBASE, KERNBASE, (uint64)etext - KERNBASE, PTE_R | PTE_X);

  // map kernel data and the physical RAM we'll make use of.
  kvmmap((uint64)etext, (uint64)etext, PHYSTOP - (uint64)etext, PTE_R | PTE_W);

  // map the trampoline for trap entry/exit to
  // the highest virtual address in the kernel.
  kvmmap(TRAMPOLINE, (uint64)trampoline, PGSIZE, PTE_R | PTE_X);
}

// Switch h/w page table register to the kernel's page table,
// and enable paging.
void kvminithart() {
  w_satp(MAKE_SATP(kernel_pagetable));
  sfence_vma();
}

void set_flags(pte_t *pte, char* flags) {
  flags[0] = (*pte & PTE_R) ? 'r' : '-';
  flags[1] = (*pte & PTE_W) ? 'w' : '-';
  flags[2] = (*pte & PTE_X) ? 'x' : '-';
  flags[3] = (*pte & PTE_U) ? 'u' : '-';
}

//implement
void _vmprint(pagetable_t pagetable, uint64 va, int level){
  char flags[5];
  flags[4] = '\0';

  if(level == 0){//leaf
    for(int i = 0; i < 512; i++){
      pte_t  *pte = &pagetable[i];
      if(!(*pte & PTE_V)) continue; //none continue
      set_flags(pte, flags);
      uint64 pa = PTE2PA(*pte);
      printf("||   ||   ||idx: %d: va: %p -> pa: %p, flags: %s\n", i, va | (i << 12), pa, flags);
    }
    return ;//important!!
  }
  //递归
  for(int i = 0; i < 512; i++){
    pte_t  *pte = &pagetable[i];
    if(!(*pte & PTE_V)) continue;
    set_flags(pte, flags);
    uint64 pa = PTE2PA(*pte);
    if(level == 1) printf("||   ||idx: %d: pa: %p, flags: %s\n", i, pa, flags);
    else printf("||idx: %d: pa: %p, flags: %s\n", i, pa, flags);
    _vmprint((pagetable_t)pa, va | (i << PXSHIFT(level)), level - 1);
  }
  return;
}

//change
void vmprint(pagetable_t pagetable){
  printf("page table %p\n", pagetable);
  _vmprint(pagetable, 0, 2);
}

// Return the address of the PTE in page table pagetable
// that corresponds to virtual address va.  If alloc!=0,
// create any required page-table pages.
//
// The risc-v Sv39 scheme has three levels of page-table
// pages. A page-table page contains 512 64-bit PTEs.
// A 64-bit virtual address is split into five fields:
//   39..63 -- must be zero.
//   30..38 -- 9 bits of level-2 index.
//   21..29 -- 9 bits of level-1 index.
//   12..20 -- 9 bits of level-0 index.
//    0..11 -- 12 bits of byte offset within the page.
pte_t *walk(pagetable_t pagetable, uint64 va, int alloc) {
  if (va >= MAXVA) panic("walk");

  for (int level = 2; level > 0; level--) {
    pte_t *pte = &pagetable[PX(level, va)];
    if (*pte & PTE_V) {
      pagetable = (pagetable_t)PTE2PA(*pte);
    } else {
      if (!alloc || (pagetable = (pde_t *)kalloc()) == 0) return 0;
      memset(pagetable, 0, PGSIZE);
      *pte = PA2PTE(pagetable) | PTE_V;
    }
  }
  return &pagetable[PX(0, va)];
}

// Look up a virtual address, return the physical address,
// or 0 if not mapped.
// Can only be used to look up user pages.
uint64 walkaddr(pagetable_t pagetable, uint64 va) {
  pte_t *pte;
  uint64 pa;

  if (va >= MAXVA) return 0;

  pte = walk(pagetable, va, 0);
  if (pte == 0) return 0;
  if ((*pte & PTE_V) == 0) return 0;
  if ((*pte & PTE_U) == 0) return 0;
  pa = PTE2PA(*pte);
  return pa;
}

// add a mapping to the kernel page table.
// only used when booting.
// does not flush TLB or enable paging.
void kvmmap(uint64 va, uint64 pa, uint64 sz, int perm) {
  if (mappages(kernel_pagetable, va, sz, pa, perm) != 0) panic("kvmmap");
}

// translate a kernel virtual address to
// a physical address. only needed for
// addresses on the stack.
// assumes va is page aligned.
uint64 kvmpa(uint64 va) {
  uint64 off = va % PGSIZE;
  pte_t *pte;
  uint64 pa;

  pte = walk(kernel_pagetable, va, 0);
  if (pte == 0) panic("kvmpa");
  if ((*pte & PTE_V) == 0) panic("kvmpa");
  pa = PTE2PA(*pte);
  return pa + off;
}

// Create PTEs for virtual addresses starting at va that refer to
// physical addresses starting at pa. va and size might not
// be page-aligned. Returns 0 on success, -1 if walk() couldn't
// allocate a needed page-table page.
int mappages(pagetable_t pagetable, uint64 va, uint64 size, uint64 pa, int perm) {
  uint64 a, last;
  pte_t *pte;

  a = PGROUNDDOWN(va);
  last = PGROUNDDOWN(va + size - 1);
  for (;;) {
    if ((pte = walk(pagetable, a, 1)) == 0) return -1;
    if (*pte & PTE_V) panic("remap");
    *pte = PA2PTE(pa) | perm | PTE_V;
    if (a == last) break;
    a += PGSIZE;
    pa += PGSIZE;
  }
  return 0;
}

// Remove npages of mappings starting from va. va must be
// page-aligned. The mappings must exist.
// Optionally free the physical memory.
void uvmunmap(pagetable_t pagetable, uint64 va, uint64 npages, int do_free) {
  uint64 a;
  pte_t *pte;

  if ((va % PGSIZE) != 0) panic("uvmunmap: not aligned");

  for (a = va; a < va + npages * PGSIZE; a += PGSIZE) {
    if ((pte = walk(pagetable, a, 0)) == 0) panic("uvmunmap: walk");
    if ((*pte & PTE_V) == 0) panic("uvmunmap: not mapped");
    if (PTE_FLAGS(*pte) == PTE_V) panic("uvmunmap: not a leaf");
    if (do_free) {
      uint64 pa = PTE2PA(*pte);
      kfree((void *)pa);
    }
    *pte = 0;
  }
}

// create an empty user page table.
// returns 0 if out of memory.
pagetable_t uvmcreate() {
  pagetable_t pagetable;
  pagetable = (pagetable_t)kalloc();
  if (pagetable == 0) return 0;
  memset(pagetable, 0, PGSIZE);
  return pagetable;
}

// Load the user initcode into address 0 of pagetable,
// for the very first process.
// sz must be less than a page.
void uvminit(pagetable_t pagetable, uchar *src, uint sz) {
  char *mem;

  if (sz >= PGSIZE) panic("inituvm: more than a page");
  mem = kalloc();
  memset(mem, 0, PGSIZE);
  mappages(pagetable, 0, PGSIZE, (uint64)mem, PTE_W | PTE_R | PTE_X | PTE_U);
  memmove(mem, src, sz);
}

// Allocate PTEs and physical memory to grow process from oldsz to
// newsz, which need not be page aligned.  Returns new size or 0 on error.
uint64 uvmalloc(pagetable_t pagetable, uint64 oldsz, uint64 newsz) {
  char *mem;
  uint64 a;

  if (newsz < oldsz) return oldsz;

  oldsz = PGROUNDUP(oldsz);
  for (a = oldsz; a < newsz; a += PGSIZE) {
    mem = kalloc();
    if (mem == 0) {
      uvmdealloc(pagetable, a, oldsz);
      return 0;
    }
    memset(mem, 0, PGSIZE);
    if (mappages(pagetable, a, PGSIZE, (uint64)mem, PTE_W | PTE_X | PTE_R | PTE_U) != 0) {
      kfree(mem);
      uvmdealloc(pagetable, a, oldsz);
      return 0;
    }
  }
  return newsz;
}

// Deallocate user pages to bring the process size from oldsz to
// newsz.  oldsz and newsz need not be page-aligned, nor does newsz
// need to be less than oldsz.  oldsz can be larger than the actual
// process size.  Returns the new process size.
uint64 uvmdealloc(pagetable_t pagetable, uint64 oldsz, uint64 newsz) {
  if (newsz >= oldsz) return oldsz;

  if (PGROUNDUP(newsz) < PGROUNDUP(oldsz)) {
    int npages = (PGROUNDUP(oldsz) - PGROUNDUP(newsz)) / PGSIZE;
    uvmunmap(pagetable, PGROUNDUP(newsz), npages, 1);
  }

  return newsz;
}

// Recursively free page-table pages.
// All leaf mappings must already have been removed.
void freewalk(pagetable_t pagetable) {
  // there are 2^9 = 512 PTEs in a page table.
  for (int i = 0; i < 512; i++) {
    pte_t pte = pagetable[i];
    if ((pte & PTE_V) && (pte & (PTE_R | PTE_W | PTE_X)) == 0) {
      // this PTE points to a lower-level page table.
      uint64 child = PTE2PA(pte);
      freewalk((pagetable_t)child);
      pagetable[i] = 0;
    } else if (pte & PTE_V) {//确保在 freewalk 函数中递归释放页表时，不会误操作已经映射到物理内存的叶节点页表项
      panic("freewalk: leaf");
    }
  }
  kfree((void *)pagetable);
}
//在清空 kernel pagetable 时不能把它们清空掉。
// void freewalk_without_leaf(pagetable_t pagetable) {
//   // there are 2^9 = 512 PTEs in a page table.
//   int free_flag = 0;
//   for (int i = 0; i < 512; i++) {
//     pte_t pte = pagetable[i];
//     if ((pte & PTE_V) && (pte & (PTE_R | PTE_W | PTE_X)) == 0) {
//       // this PTE points to a lower-level page table.
//       uint64 child = PTE2PA(pte);
//       freewalk_without_leaf((pagetable_t)child);
//       pagetable[i] = 0;
//     } //else if (pte & PTE_V) {//确保在 freewalk 函数中递归释放页表时，不会误操作已经映射到物理内存的叶节点页表项
//     //   panic("freewalk: leaf");
//     // }
//   }
//   kfree((void *)pagetable);
// }
//跟地址和移位有关均用uint64，void*
void freewalk_without_leaf(pagetable_t kpagetable) {
  int free_num = 0;
  for(uint64 i = 0; i < 512; ++i) {
    pte_t pte = kpagetable[i];
    if(!(pte & PTE_V)) continue;//跟叶子无关，不需要判断权限
    pagetable_t sub_page = (pagetable_t)PTE2PA(pte);
    for(uint64 j = 0; j < 512; ++j) {
      if(!(sub_page[j] & PTE_V)) continue;
      uint64 va = ((i << 18) | (j << 9)) << 12;
      //只有在内核态上方才可以，地址合法  
      if(va >= PLIC) {
        kfree((void*)PTE2PA(sub_page[j]));
        ++free_num;
      }
    }
    kfree((void*)sub_page), ++free_num;
  }
  kfree((void*)kpagetable), ++free_num;
}
// Free user memory pages,
// then free page-table pages.
void uvmfree(pagetable_t pagetable, uint64 sz) {
  if (sz > 0) uvmunmap(pagetable, 0, PGROUNDUP(sz) / PGSIZE, 1);
  freewalk(pagetable);
}

// Given a parent process's page table, copy
// its memory into a child's page table.
// Copies both the page table and the
// physical memory.
// returns 0 on success, -1 on failure.
// frees any allocated pages on failure.
int uvmcopy(pagetable_t old, pagetable_t new, uint64 sz) {
  pte_t *pte;
  uint64 pa, i;
  uint flags;
  char *mem;

  for (i = 0; i < sz; i += PGSIZE) {
    if ((pte = walk(old, i, 0)) == 0) panic("uvmcopy: pte should exist");
    if ((*pte & PTE_V) == 0) panic("uvmcopy: page not present");
    pa = PTE2PA(*pte);
    flags = PTE_FLAGS(*pte);
    if ((mem = kalloc()) == 0) goto err;
    memmove(mem, (char *)pa, PGSIZE);
    if (mappages(new, i, PGSIZE, (uint64)mem, flags) != 0) {
      kfree(mem);
      goto err;
    }
  }
  return 0;

err:
  uvmunmap(new, 0, i / PGSIZE, 1);
  return -1;
}

// mark a PTE invalid for user access.
// used by exec for the user stack guard page.
void uvmclear(pagetable_t pagetable, uint64 va) {
  pte_t *pte;

  pte = walk(pagetable, va, 0);
  if (pte == 0) panic("uvmclear");
  *pte &= ~PTE_U;
}

// Copy from kernel to user.
// Copy len bytes from src to virtual address dstva in a given page table.
// Return 0 on success, -1 on error.
int copyout(pagetable_t pagetable, uint64 dstva, char *src, uint64 len) {
  uint64 n, va0, pa0;

  while (len > 0) {
    va0 = PGROUNDDOWN(dstva);
    pa0 = walkaddr(pagetable, va0);
    if (pa0 == 0) return -1;
    n = PGSIZE - (dstva - va0);
    if (n > len) n = len;
    memmove((void *)(pa0 + (dstva - va0)), src, n);

    len -= n;
    src += n;
    dstva = va0 + PGSIZE;
  }
  return 0;
}

// Copy from user to kernel.
// Copy len bytes to dst from virtual address srcva in a given page table.
// Return 0 on success, -1 on error.
// int copyin(pagetable_t pagetable, char *dst, uint64 srcva, uint64 len) {
//   uint64 n, va0, pa0;

//   while (len > 0) {
//     va0 = PGROUNDDOWN(srcva);
//     pa0 = walkaddr(pagetable, va0);
//     if (pa0 == 0) return -1;
//     n = PGSIZE - (srcva - va0);
//     if (n > len) n = len;
//     memmove(dst, (void *)(pa0 + (srcva - va0)), n);

//     len -= n;
//     dst += n;
//     srcva = va0 + PGSIZE;
//   }
//   return 0;
// }

// Copy a null-terminated string from user to kernel.
// Copy bytes to dst from virtual address srcva in a given page table,
// until a '\0', or max.
// Return 0 on success, -1 on error.
// int copyinstr(pagetable_t pagetable, char *dst, uint64 srcva, uint64 max) {
//   uint64 n, va0, pa0;
//   int got_null = 0;

//   while (got_null == 0 && max > 0) {
//     va0 = PGROUNDDOWN(srcva);
//     pa0 = walkaddr(pagetable, va0);
//     if (pa0 == 0) return -1;
//     n = PGSIZE - (srcva - va0);
//     if (n > max) n = max;

//     char *p = (char *)(pa0 + (srcva - va0));
//     while (n > 0) {
//       if (*p == '\0') {
//         *dst = '\0';
//         got_null = 1;
//         break;
//       } else {
//         *dst = *p;
//       }
//       --n;
//       --max;
//       p++;
//       dst++;
//     }

//     srcva = va0 + PGSIZE;
//   }
//   if (got_null) {
//     return 0;
//   } else {
//     return -1;
//   }
// }

// check if use global kpgtbl or not
int test_pagetable() {
  uint64 satp = r_satp();
  uint64 gsatp = MAKE_SATP(kernel_pagetable);
  printf("test_pagetable: %d\n", satp != gsatp);
  return satp != gsatp;
}

//把进程的用户页表映射到内核页表
int sync_pagetable(pagetable_t pagetable, pagetable_t kpagetable) {
  uint64 va;
  for(uint64 i = 0; i < 512;++i) {
    if(!(pagetable[i] & PTE_V)) continue;
    va = (i << 18) << 12;  //L0
    if(va >= PLIC)  break;//地址上界为 PLIC
    if(!(kpagetable[i] & PTE_V)) {
      void* p = kalloc();  
      if(p == 0)  return -1; //没有了
      memset(p, PGSIZE, 0);
      kpagetable[i] = PA2PTE(p) | PTE_V; //设置为有效,一定要记得（还是大眼观察比较爽！！）
    }
    //二级页表
    pagetable_t sub_p = (pagetable_t)PTE2PA(pagetable[i]), sub_k = (pagetable_t)PTE2PA(kpagetable[i]);
    for(uint64 j = 0; j < 512; ++j) {
      va = ((i << 18) | (j << 9)) << 12;//页目录i, 页表j 然后或
      if(va >= PLIC) break;
      sub_k[j] = sub_p[j];
    }
  }
  return 0;
}

int copyin(pagetable_t pagetable, char *dst, uint64 srcva, uint64 len) {
  w_sstatus(r_sstatus() | SSTATUS_SUM);
  int ret = copyin_new(pagetable, dst, srcva, len);
  w_sstatus(r_sstatus() & ~SSTATUS_SUM);
  return ret;
}

int copyinstr(pagetable_t pagetable, char *dst, uint64 srcva, uint64 max) {
  w_sstatus(r_sstatus() | SSTATUS_SUM);
  int ret = copyinstr_new(pagetable, dst, srcva, max);
  w_sstatus(r_sstatus() & ~SSTATUS_SUM);
  return ret;
}

// pagetable_t proc_kpagetable(struct proc *p) {
//   pagetable_t kp_pagetable = (pagetable_t)kalloc(); //kp means kernel proc pagetable
//   memset(kp_pagetable, 0, PGSIZE);

//   if (kp_pagetable == 0) return 0;
//   // uart registers
//   if (mappages(kp_pagetable, UART0, PGSIZE, UART0, PTE_R | PTE_W) < 0) goto fail_uart;

//   // virtio mmio disk interface
//   if (mappages(kp_pagetable, VIRTIO0, PGSIZE, VIRTIO0, PTE_R | PTE_W) < 0) goto fail_virtio;

//   // PLIC
//   if (mappages(kp_pagetable, PLIC, 0x400000, PLIC, PTE_R | PTE_W) < 0) goto fail_plic;

//   // map kernel text executable and read-only.
//   if (mappages(kp_pagetable, KERNBASE, (uint64)etext - KERNBASE, KERNBASE, PTE_R | PTE_X) < 0) goto fail_text;

//   // map kernel data and the physical RAM we'll make use of.
//   if (mappages(kp_pagetable, (uint64)etext, PHYSTOP - (uint64)etext, (uint64)etext, PTE_R | PTE_W) < 0) goto fail_data;

//   // map the trampoline for trap entry/exit to
//   // the highest virtual address in the kernel.
//   if (mappages(kp_pagetable, TRAMPOLINE, PGSIZE, (uint64)trampoline, PTE_R | PTE_X) < 0) goto fail_trampoline;
  
//   // 记得内核栈也要映射！！！
//   if(mappages(kp_pagetable, p->kstack, PGSIZE, p->kstack_pa, PTE_R | PTE_W) < 0) goto fail_kstack;

//   return kp_pagetable;
// // 一旦映射失败，解除所有映射`（from clouder）`增加错误处理
// fail_kstack:
//   uvmunmap(kp_pagetable, TRAMPOLINE, PGSIZE / PGSIZE, 0);
// fail_trampoline:
//   uvmunmap(kp_pagetable, (uint64)etext, (PHYSTOP - (uint64)etext) / PGSIZE, 0);
// fail_data:
//   uvmunmap(kp_pagetable, KERNBASE, ((uint64)etext - KERNBASE) / PGSIZE, 0);
// fail_text:
//   uvmunmap(kp_pagetable, PLIC, 0x400000 / PGSIZE, 0);
// fail_plic:
//   uvmunmap(kp_pagetable, VIRTIO0, PGSIZE / PGSIZE, 0);
// fail_virtio:
//   uvmunmap(kp_pagetable, UART0, PGSIZE / PGSIZE, 0);
// fail_uart:
//   uvmfree(kp_pagetable, 0);
//   return 0;
// }
// //实现的时候不要映射CLINT，否则会在任务三发生地址重合问题

// void proc_freek_pagetable(pagetable_t pagetable, uint64 kstack_va) {
//   uvmunmap(pagetable, kstack_va, PGSIZE / PGSIZE, 0);
//   uvmunmap(pagetable, (uint64)etext, (PHYSTOP - (uint64)etext) / PGSIZE, 0);
//   uvmunmap(pagetable, KERNBASE, (uint64)etext - KERNBASE / PGSIZE, 0);
//   uvmunmap(pagetable, PLIC, 0x400000 / PGSIZE, 0);
//   uvmunmap(pagetable, VIRTIO0, PGSIZE / PGSIZE, 0);
//   uvmunmap(pagetable, UART0, PGSIZE / PGSIZE, 0);
//   uvmfree(pagetable, 0);//the k_pagetable is the copy so the length is the same!
// }
// // Free user memory pages,
// // then free page-table pages.
// void uvmfree(pagetable_t pagetable, uint64 sz) {
//   if (sz > 0) uvmunmap(pagetable, 0, PGROUNDUP(sz) / PGSIZE, 1);
//   freewalk(pagetable);
// }