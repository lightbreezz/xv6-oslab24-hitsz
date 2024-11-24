// Physical memory allocator, for user processes,
// kernel stacks, page-table pages,
// and pipe buffers. Allocates whole 4096-byte pages.

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "riscv.h"
#include "defs.h"
#include "proc.h"

void freerange_cpu(void *pa_start, void *pa_end, int id);
void kfree_cpu(void *pa, int id);

extern char end[]; // first address after kernel.
                   // defined by kernel.ld.

struct run {
  struct run *next;
};//每个 run 结构体代表一个可用的内存块，通过 next 指针链接成一个链表。

struct {
  struct spinlock lock;
  struct run *freelist;
  uint64 freenum;
} kmem[NCPU];


//使用push_off()可以关闭中断，使用pop_off()可以打开中断,忘记用也能过？？
// void
// kinit()
// {
//   for(int i = 0 ; i< NCPU; i++)
//     if(cpus[i].avai)
//       printf("cpu %d is avaiable\n", i);
//   for(int i = 0 ; i< NCPU; i++)
//     initlock(&kmem[i].lock, "kmem");
//   //freerange(end, (void*)PHYSTOP);
//   //let me rewrite the freerange
//   char *p;
//   p = (char*)PGROUNDUP((uint64)end);//the end value is the start?!
//   int last = 0; //最近分配的CPU
//   for(; p + PGSIZE <= (char*)PHYSTOP; p += PGSIZE)
//     //kfree(p);
//     //修改调度方式，找到下一个CPU进行分配
//     while(!cpus[last].avai) last = (last + 1) % NCPU;
//     //分配 kalloc
//     acquire(&kmem[last].lock);
//     struct run *r = (struct run*)p;
//     r->next = kmem[last].freelist;
//     kmem[last].freelist = r;
//     release(&kmem[last].lock);
  
//     last = (last + 1) % NCPU;
// }


void
kinit()
{
  for(int i = 0 ; i< NCPU; i++)
    initlock(&kmem[i].lock, "kmem");

  int cpu_cnt = 0;
  int avai_cpus[NCPU]; //有多少空闲的
  for(int i = 0 ; i< NCPU; i++)
    if(cpus[i].avai)
      avai_cpus[cpu_cnt++] = i; //空闲记录

  uint64 start = PGROUNDUP((uint64)end);
  uint64 len = (PHYSTOP - start) / cpu_cnt; //每个 CPU 分配的内存长度freelist ，向下取整，最后丢给最后一个CPU
  //now_end 指向每个CPU分配区域的最后一个完整页面的头部。
  uint64 now_start = start, now_end = start + len;
  memset((void*)start, 1, PHYSTOP - start); // fill with junk at once
  for(int i = 0; i < cpu_cnt - 1; ++i) {
    freerange_cpu((void*)now_start, (void*)now_end, avai_cpus[i]);//avai_cpus[i] is id
    // now_start = now_end + PGSIZE; //更新起始地址
    // now_end = now_start + len - PGSIZE; 
    now_end += len, now_start += len;
  }
  // 最后一个记得特判！！
  freerange_cpu((void*)now_start, (void*)PHYSTOP, avai_cpus[cpu_cnt - 1]);

  // int total =0;
  // for(int i = 0; i < cpu_cnt; ++i) 
  // {
  //   acquire(&kmem[avai_cpus[i]].lock);    
  //   printf("freeunm %d\n", kmem[avai_cpus[i]].freenum);
  //   total += kmem[avai_cpus[i]].freenum;
  //   release(&kmem[avai_cpus[i]].lock);    
  // }
  // printf("total free page %d\n", total);
}



void
freerange_cpu(void *pa_start, void *pa_end, int id)
{
  char *p;
  p = (char*)PGROUNDUP((uint64)pa_start);
  for(; p + PGSIZE <= (char*)pa_end; p += PGSIZE)
    kfree_cpu(p, id);
}

void freerange(void *pa_start, void *pa_end)
{
  push_off();
  int id = cpuid();
  pop_off();
  freerange_cpu(pa_start, pa_end, id );
}

// Free the page of physical memory pointed at by v,
// which normally should have been returned by a
// call to kalloc().  (The exception is when
// initializing the allocator; see kinit above.)
void
kfree_cpu(void *pa, int id)
{
  struct run *r;

  if(((uint64)pa % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("kfree");

  // Fill with junk to catch dangling refs.
  memset(pa, 1, PGSIZE);

  r = (struct run*)pa;

  acquire(&kmem[id].lock);
  r->next = kmem[id].freelist;
  kmem[id].freelist = r;
  kmem[id].freenum++;
  release(&kmem[id].lock);
}

void 
kfree(void *pa)
{
  push_off();
  int id = cpuid();
  pop_off();
  kfree_cpu(pa, id);
}


// Allocate one 4096-byte page of physical memory.
// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.

void *
kalloc_cpu(int cpu_id)
{
  struct run *r;

  acquire(&kmem[cpu_id].lock);  //先🔒内存不够
  r = kmem[cpu_id].freelist;
  if(r) {
    kmem[cpu_id].freelist = r->next;
    kmem[cpu_id].freenum--;
  }
  release(&kmem[cpu_id].lock);

  if(r)
     memset((char*)r, 5, PGSIZE); // fill with junk
  else {
    int max_free = kmem[0].freenum, max_free_id = 0;
    for (int i = 1; i < NCPU; ++i)
      if (kmem[i].freenum > max_free)
        max_free = kmem[i].freenum, max_free_id = i;
    //没有空闲块
    if(max_free_id == cpu_id || max_free == 0) return (void*)r; 
    //s small b big
    int s = cpu_id, b = max_free_id; 
    if(cpu_id > max_free_id) 
      s = max_free_id, b = cpu_id;
    //这里规定先锁 id 小的，再锁大的。
    acquire(&kmem[s].lock);
    acquire(&kmem[b].lock);
    // 偷的时候直接偷一半，避免多次偷
    int steal_num = (kmem[max_free_id].freenum) / 2;
    //printf("steal %d from %d to %d\n", steal_num, max_free_id, cpu_id);
    kmem[max_free_id].freenum -= steal_num, kmem[cpu_id].freenum += steal_num;
    //链表互指
    for (int i = 0; i < steal_num; ++i){ //不能加等号，调bug一下午？？！！
      struct run *p = kmem[max_free_id].freelist;
      kmem[max_free_id].freelist = p->next;
      p->next = kmem[cpu_id].freelist;
      kmem[cpu_id].freelist = p;
    }
    //完成分配
    if (kmem[cpu_id].freelist)
    {
      r = kmem[cpu_id].freelist;
      kmem[cpu_id].freelist = r->next;
      kmem[cpu_id].freenum--;
    }
    release(&kmem[b].lock);
    release(&kmem[s].lock);
  }
  return (void*)r;
}

void *
kalloc(void)
{
  push_off();
  int id = cpuid();
  pop_off();
  return kalloc_cpu(id);
}



