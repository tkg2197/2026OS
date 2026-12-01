# lab5

下面是我的一些个人优化。



## 页表分配失败时的回滚机制

有时页表分配会报错。例如，用户通过 `mmap` 申请 100 个物理页，但是系统在分配第 60 个页面时耗尽了物理内存。

如果采用简单的逐页映射方案，就会出现前 59 页已经建立映射，但整个系统调用却返回失败的问题。

现在的方案利用RSW位，将本次操作中新建立的叶子页表项和中间页表项都标记为临时状态

```c
#define PTE_STAGED (1ul << 8)
```

![img](data:image/svg+xml;charset=utf-8,%3Csvg%20font-family%3D%22-apple-system-body%2C%20ui-sans-serif%2C%20-apple-system%2C%20system-ui%2C%20%26quot%3BSegoe%20UI%26quot%3B%2C%20Helvetica%2C%20%26quot%3BApple%20Color%20Emoji%26quot%3B%2C%20Arial%2C%20sans-serif%2C%20%26quot%3BSegoe%20UI%20Emoji%26quot%3B%2C%20%26quot%3BSegoe%20UI%20Symbol%26quot%3B%22%20font-weight%3D%22400%22%20data-d-component%3D%22svg%22%20fill%3D%22currentColor%22%20style%3D%22color%3Argb(13%2C%2013%2C%2013)%22%20viewBox%3D%220%200%20340%20174%22%20width%3D%22100%25%22%20xmlns%3D%22http%3A%2F%2Fwww.w3.org%2F2000%2Fsvg%22%3E%3Crect%20x%3D%2276%22%20y%3D%225%22%20width%3D%22188%22%20height%3D%2230%22%20rx%3D%226%22%20fill%3D%22%2364748b%22%20fill-opacity%3D%22.14%22%20stroke%3D%22%2394a3b8%22%2F%3E%3Ctext%20x%3D%22170%22%20y%3D%2224%22%20font-size%3D%2212%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%3E%E7%94%B3%E8%AF%B7%E5%B9%B6%E5%BB%BA%E7%AB%8B%E4%B8%B4%E6%97%B6%E6%98%A0%E5%B0%84%3C%2Ftext%3E%3Cpath%20d%3D%22M170%2035%20V48%22%20stroke%3D%22currentColor%22%20opacity%3D%22.5%22%2F%3E%3Crect%20x%3D%2220%22%20y%3D%2250%22%20width%3D%2255%22%20height%3D%2235%22%20rx%3D%224%22%20fill%3D%22%23eab308%22%20fill-opacity%3D%22.16%22%20stroke%3D%22%23ca8a04%22%2F%3E%3Ctext%20x%3D%2247.5%22%20y%3D%2264%22%20font-size%3D%2210%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%3EPTE%201%3C%2Ftext%3E%3Ctext%20x%3D%2247.5%22%20y%3D%2277%22%20font-size%3D%229%22%20text-anchor%3D%22middle%22%20fill%3D%22%23ca8a04%22%3ESTAGED%3C%2Ftext%3E%3Crect%20x%3D%2281%22%20y%3D%2250%22%20width%3D%2255%22%20height%3D%2235%22%20rx%3D%224%22%20fill%3D%22%23eab308%22%20fill-opacity%3D%22.16%22%20stroke%3D%22%23ca8a04%22%2F%3E%3Ctext%20x%3D%22108.5%22%20y%3D%2264%22%20font-size%3D%2210%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%3EPTE%202%3C%2Ftext%3E%3Ctext%20x%3D%22108.5%22%20y%3D%2277%22%20font-size%3D%229%22%20text-anchor%3D%22middle%22%20fill%3D%22%23ca8a04%22%3ESTAGED%3C%2Ftext%3E%3Crect%20x%3D%22142%22%20y%3D%2250%22%20width%3D%2255%22%20height%3D%2235%22%20rx%3D%224%22%20fill%3D%22%23eab308%22%20fill-opacity%3D%22.16%22%20stroke%3D%22%23ca8a04%22%2F%3E%3Ctext%20x%3D%22169.5%22%20y%3D%2264%22%20font-size%3D%2210%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%3EPTE%203%3C%2Ftext%3E%3Ctext%20x%3D%22169.5%22%20y%3D%2277%22%20font-size%3D%229%22%20text-anchor%3D%22middle%22%20fill%3D%22%23ca8a04%22%3ESTAGED%3C%2Ftext%3E%3Crect%20x%3D%22203%22%20y%3D%2250%22%20width%3D%2255%22%20height%3D%2235%22%20rx%3D%224%22%20fill%3D%22%23eab308%22%20fill-opacity%3D%22.16%22%20stroke%3D%22%23ca8a04%22%2F%3E%3Ctext%20x%3D%22230.5%22%20y%3D%2264%22%20font-size%3D%2210%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%3EPTE%204%3C%2Ftext%3E%3Ctext%20x%3D%22230.5%22%20y%3D%2277%22%20font-size%3D%229%22%20text-anchor%3D%22middle%22%20fill%3D%22%23ca8a04%22%3ESTAGED%3C%2Ftext%3E%3Crect%20x%3D%22264%22%20y%3D%2250%22%20width%3D%2255%22%20height%3D%2235%22%20rx%3D%224%22%20fill%3D%22%23eab308%22%20fill-opacity%3D%22.16%22%20stroke%3D%22%23ca8a04%22%2F%3E%3Ctext%20x%3D%22291.5%22%20y%3D%2264%22%20font-size%3D%2210%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%3EPTE%205%3C%2Ftext%3E%3Ctext%20x%3D%22291.5%22%20y%3D%2277%22%20font-size%3D%229%22%20text-anchor%3D%22middle%22%20fill%3D%22%23ca8a04%22%3ESTAGED%3C%2Ftext%3E%3Cpath%20d%3D%22M170%2086%20V99%20H83%20V116%20M170%2099%20H257%20V116%22%20fill%3D%22none%22%20stroke%3D%22currentColor%22%20opacity%3D%22.5%22%2F%3E%3Cpath%20d%3D%22M79%20111%20L83%20117%20L87%20111%20M253%20111%20L257%20117%20L261%20111%22%20fill%3D%22none%22%20stroke%3D%22currentColor%22%20opacity%3D%22.5%22%2F%3E%3Crect%20x%3D%227%22%20y%3D%22118%22%20width%3D%22152%22%20height%3D%2249%22%20rx%3D%226%22%20fill%3D%22%2316a34a%22%20fill-opacity%3D%22.09%22%20stroke%3D%22%2316a34a%22%2F%3E%3Crect%20x%3D%22181%22%20y%3D%22118%22%20width%3D%22152%22%20height%3D%2249%22%20rx%3D%226%22%20fill%3D%22%23dc2626%22%20fill-opacity%3D%22.07%22%20stroke%3D%22%23dc2626%22%2F%3E%3Ctext%20x%3D%2283%22%20y%3D%22137%22%20font-size%3D%2212%22%20fill%3D%22%2316a34a%22%20text-anchor%3D%22middle%22%3E%E5%85%A8%E9%83%A8%E6%88%90%E5%8A%9F%EF%BC%9ACommit%3C%2Ftext%3E%3Ctext%20x%3D%2283%22%20y%3D%22153%22%20font-size%3D%2211%22%20fill%3D%22currentColor%22%20text-anchor%3D%22middle%22%3E%E6%B8%85%E9%99%A4%E4%B8%B4%E6%97%B6%E6%A0%87%E8%AE%B0%3C%2Ftext%3E%3Ctext%20x%3D%22257%22%20y%3D%22137%22%20font-size%3D%2212%22%20fill%3D%22%23dc2626%22%20text-anchor%3D%22middle%22%3E%E4%B8%AD%E9%80%94%E5%A4%B1%E8%B4%A5%EF%BC%9ARollback%3C%2Ftext%3E%3Ctext%20x%3D%22257%22%20y%3D%22153%22%20font-size%3D%2211%22%20fill%3D%22currentColor%22%20text-anchor%3D%22middle%22%3E%E6%92%A4%E9%94%80%E6%98%A0%E5%B0%84%E5%B9%B6%E9%87%8A%E6%94%BE%E8%B5%84%E6%BA%90%3C%2Ftext%3E%3C%2Fsvg%3E)

在完成分配后，`vm_finish()` 进入回滚路径，递归遍历页表，检查哪些 PTE 设置了 `PTE_STAGED`。接下来，如果全部映射成功就提交这些映射（去除PTE_STAGED)，如果失败的话就回滚。可以概括成下面的代码：

```c
for (int i = 0; i < 100; i++) {
    if (vm_stage_page(...) < 0) {
        vm_finish(pagetable, 0);  // 回滚事务
        return -1;
    }
}

vm_finish(pagetable, 1);  // 提交事务
return 0;
```

这样做不仅能回收申请失败前已经分配的数据页，还能回收本次操作中新创建的中间页表页，同时避免破坏之前已经存在的映射。



## 优化遍历页表的算法

普通 `vm_finish()` 调用的 `finish()` 函数会递归遍历所有有效的中间页表，并检查每张页表中的 512 个 PTE。即使本次事务只新增一个页面，也会检查整个地址空间已经建立的页表结构。

![img](data:image/svg+xml;charset=utf-8,%3Csvg%20font-family%3D%22-apple-system-body%2C%20ui-sans-serif%2C%20-apple-system%2C%20system-ui%2C%20%26quot%3BSegoe%20UI%26quot%3B%2C%20Helvetica%2C%20%26quot%3BApple%20Color%20Emoji%26quot%3B%2C%20Arial%2C%20sans-serif%2C%20%26quot%3BSegoe%20UI%20Emoji%26quot%3B%2C%20%26quot%3BSegoe%20UI%20Symbol%26quot%3B%22%20font-weight%3D%22400%22%20data-d-component%3D%22svg%22%20fill%3D%22currentColor%22%20style%3D%22color%3Argb(13%2C%2013%2C%2013)%22%20viewBox%3D%220%200%20340%20205%22%20width%3D%22100%25%22%20xmlns%3D%22http%3A%2F%2Fwww.w3.org%2F2000%2Fsvg%22%3E%3Cg%20transform%3D%22translate(0%2C0)%22%3E%3Ctext%20x%3D%2282%22%20y%3D%2215%22%20text-anchor%3D%22middle%22%20font-size%3D%2212%22%20font-weight%3D%22600%22%20fill%3D%22currentColor%22%3E%E5%BD%93%E5%89%8D%EF%BC%9A%E5%85%A8%E9%87%8F%E9%81%8D%E5%8E%86%3C%2Ftext%3E%3Crect%20x%3D%2264%22%20y%3D%2229%22%20width%3D%2236%22%20height%3D%2225%22%20rx%3D%223%22%20fill%3D%22%23eab308%22%20fill-opacity%3D%22.2%22%20stroke%3D%22%23ca8a04%22%2F%3E%3Ctext%20x%3D%2282%22%20y%3D%2245%22%20text-anchor%3D%22middle%22%20font-size%3D%2210%22%20fill%3D%22currentColor%22%3E%E6%A0%B9%3C%2Ftext%3E%3Cpath%20d%3D%22M82%2054%20L26%2076%22%20stroke%3D%22%23ca8a04%22%20opacity%3D%221%22%20fill%3D%22none%22%2F%3E%3Crect%20x%3D%226%22%20y%3D%2276%22%20width%3D%2240%22%20height%3D%2226%22%20rx%3D%223%22%20fill%3D%22%23eab308%22%20fill-opacity%3D%22.15%22%20stroke%3D%22%23ca8a04%22%2F%3E%3Cpath%20d%3D%22M26%20102%20L14%20126%22%20stroke%3D%22%23ca8a04%22%20opacity%3D%221%22%2F%3E%3Crect%20x%3D%224%22%20y%3D%22126%22%20width%3D%2220%22%20height%3D%2224%22%20rx%3D%222%22%20fill%3D%22%23eab308%22%20fill-opacity%3D%22.2%22%20stroke%3D%22%23ca8a04%22%2F%3E%3Cpath%20d%3D%22M26%20102%20L38%20126%22%20stroke%3D%22%23ca8a04%22%20opacity%3D%221%22%2F%3E%3Crect%20x%3D%2228%22%20y%3D%22126%22%20width%3D%2220%22%20height%3D%2224%22%20rx%3D%222%22%20fill%3D%22%23eab308%22%20fill-opacity%3D%22.2%22%20stroke%3D%22%23ca8a04%22%2F%3E%3Cpath%20d%3D%22M82%2054%20L82%2076%22%20stroke%3D%22%23ca8a04%22%20opacity%3D%221%22%20fill%3D%22none%22%2F%3E%3Crect%20x%3D%2262%22%20y%3D%2276%22%20width%3D%2240%22%20height%3D%2226%22%20rx%3D%223%22%20fill%3D%22%23eab308%22%20fill-opacity%3D%22.15%22%20stroke%3D%22%23ca8a04%22%2F%3E%3Cpath%20d%3D%22M82%20102%20L70%20126%22%20stroke%3D%22%23ca8a04%22%20opacity%3D%221%22%2F%3E%3Crect%20x%3D%2260%22%20y%3D%22126%22%20width%3D%2220%22%20height%3D%2224%22%20rx%3D%222%22%20fill%3D%22%23eab308%22%20fill-opacity%3D%22.2%22%20stroke%3D%22%23ca8a04%22%2F%3E%3Cpath%20d%3D%22M82%20102%20L94%20126%22%20stroke%3D%22%23ca8a04%22%20opacity%3D%221%22%2F%3E%3Crect%20x%3D%2284%22%20y%3D%22126%22%20width%3D%2220%22%20height%3D%2224%22%20rx%3D%222%22%20fill%3D%22%23eab308%22%20fill-opacity%3D%22.2%22%20stroke%3D%22%23ca8a04%22%2F%3E%3Cpath%20d%3D%22M82%2054%20L138%2076%22%20stroke%3D%22%23ca8a04%22%20opacity%3D%221%22%20fill%3D%22none%22%2F%3E%3Crect%20x%3D%22118%22%20y%3D%2276%22%20width%3D%2240%22%20height%3D%2226%22%20rx%3D%223%22%20fill%3D%22%23eab308%22%20fill-opacity%3D%22.15%22%20stroke%3D%22%23ca8a04%22%2F%3E%3Cpath%20d%3D%22M138%20102%20L126%20126%22%20stroke%3D%22%23ca8a04%22%20opacity%3D%221%22%2F%3E%3Crect%20x%3D%22116%22%20y%3D%22126%22%20width%3D%2220%22%20height%3D%2224%22%20rx%3D%222%22%20fill%3D%22%23eab308%22%20fill-opacity%3D%22.2%22%20stroke%3D%22%23ca8a04%22%2F%3E%3Cpath%20d%3D%22M138%20102%20L150%20126%22%20stroke%3D%22%23ca8a04%22%20opacity%3D%221%22%2F%3E%3Crect%20x%3D%22140%22%20y%3D%22126%22%20width%3D%2220%22%20height%3D%2224%22%20rx%3D%222%22%20fill%3D%22%2316a34a%22%20fill-opacity%3D%22.2%22%20stroke%3D%22%2316a34a%22%2F%3E%3Ctext%20x%3D%2282%22%20y%3D%22173%22%20font-size%3D%2211%22%20fill%3D%22currentColor%22%20text-anchor%3D%22middle%22%3E%E6%A3%80%E6%9F%A5%E6%97%A0%E5%85%B3%E9%A1%B5%E8%A1%A8%3C%2Ftext%3E%3C%2Fg%3E%3Cg%20transform%3D%22translate(172%2C0)%22%3E%3Ctext%20x%3D%2282%22%20y%3D%2215%22%20text-anchor%3D%22middle%22%20font-size%3D%2212%22%20font-weight%3D%22600%22%20fill%3D%22currentColor%22%3E%E4%BC%98%E5%8C%96%EF%BC%9A%E5%B1%80%E9%83%A8%E9%81%8D%E5%8E%86%3C%2Ftext%3E%3Crect%20x%3D%2264%22%20y%3D%2229%22%20width%3D%2236%22%20height%3D%2225%22%20rx%3D%223%22%20fill%3D%22%23eab308%22%20fill-opacity%3D%22.2%22%20stroke%3D%22%23ca8a04%22%2F%3E%3Ctext%20x%3D%2282%22%20y%3D%2245%22%20text-anchor%3D%22middle%22%20font-size%3D%2210%22%20fill%3D%22currentColor%22%3E%E6%A0%B9%3C%2Ftext%3E%3Cpath%20d%3D%22M82%2054%20L26%2076%22%20stroke%3D%22%2394a3b8%22%20opacity%3D%220.4%22%20fill%3D%22none%22%2F%3E%3Crect%20x%3D%226%22%20y%3D%2276%22%20width%3D%2240%22%20height%3D%2226%22%20rx%3D%223%22%20fill%3D%22%2394a3b8%22%20fill-opacity%3D%22.15%22%20stroke%3D%22%2394a3b8%22%2F%3E%3Cpath%20d%3D%22M26%20102%20L14%20126%22%20stroke%3D%22%2394a3b8%22%20opacity%3D%220.4%22%2F%3E%3Crect%20x%3D%224%22%20y%3D%22126%22%20width%3D%2220%22%20height%3D%2224%22%20rx%3D%222%22%20fill%3D%22%2394a3b8%22%20fill-opacity%3D%22.2%22%20stroke%3D%22%2394a3b8%22%2F%3E%3Cpath%20d%3D%22M26%20102%20L38%20126%22%20stroke%3D%22%2394a3b8%22%20opacity%3D%220.4%22%2F%3E%3Crect%20x%3D%2228%22%20y%3D%22126%22%20width%3D%2220%22%20height%3D%2224%22%20rx%3D%222%22%20fill%3D%22%2394a3b8%22%20fill-opacity%3D%22.2%22%20stroke%3D%22%2394a3b8%22%2F%3E%3Cpath%20d%3D%22M82%2054%20L82%2076%22%20stroke%3D%22%2394a3b8%22%20opacity%3D%220.4%22%20fill%3D%22none%22%2F%3E%3Crect%20x%3D%2262%22%20y%3D%2276%22%20width%3D%2240%22%20height%3D%2226%22%20rx%3D%223%22%20fill%3D%22%2394a3b8%22%20fill-opacity%3D%22.15%22%20stroke%3D%22%2394a3b8%22%2F%3E%3Cpath%20d%3D%22M82%20102%20L70%20126%22%20stroke%3D%22%2394a3b8%22%20opacity%3D%220.4%22%2F%3E%3Crect%20x%3D%2260%22%20y%3D%22126%22%20width%3D%2220%22%20height%3D%2224%22%20rx%3D%222%22%20fill%3D%22%2394a3b8%22%20fill-opacity%3D%22.2%22%20stroke%3D%22%2394a3b8%22%2F%3E%3Cpath%20d%3D%22M82%20102%20L94%20126%22%20stroke%3D%22%2394a3b8%22%20opacity%3D%220.4%22%2F%3E%3Crect%20x%3D%2284%22%20y%3D%22126%22%20width%3D%2220%22%20height%3D%2224%22%20rx%3D%222%22%20fill%3D%22%2394a3b8%22%20fill-opacity%3D%22.2%22%20stroke%3D%22%2394a3b8%22%2F%3E%3Cpath%20d%3D%22M82%2054%20L138%2076%22%20stroke%3D%22%23ca8a04%22%20opacity%3D%221%22%20fill%3D%22none%22%2F%3E%3Crect%20x%3D%22118%22%20y%3D%2276%22%20width%3D%2240%22%20height%3D%2226%22%20rx%3D%223%22%20fill%3D%22%23eab308%22%20fill-opacity%3D%22.15%22%20stroke%3D%22%23ca8a04%22%2F%3E%3Cpath%20d%3D%22M138%20102%20L126%20126%22%20stroke%3D%22%2394a3b8%22%20opacity%3D%220.4%22%2F%3E%3Crect%20x%3D%22116%22%20y%3D%22126%22%20width%3D%2220%22%20height%3D%2224%22%20rx%3D%222%22%20fill%3D%22%2394a3b8%22%20fill-opacity%3D%22.2%22%20stroke%3D%22%2394a3b8%22%2F%3E%3Cpath%20d%3D%22M138%20102%20L150%20126%22%20stroke%3D%22%23ca8a04%22%20opacity%3D%221%22%2F%3E%3Crect%20x%3D%22140%22%20y%3D%22126%22%20width%3D%2220%22%20height%3D%2224%22%20rx%3D%222%22%20fill%3D%22%2316a34a%22%20fill-opacity%3D%22.2%22%20stroke%3D%22%2316a34a%22%2F%3E%3Ctext%20x%3D%2282%22%20y%3D%22173%22%20font-size%3D%2211%22%20fill%3D%22currentColor%22%20text-anchor%3D%22middle%22%3E%E5%8F%AA%E5%A4%84%E7%90%86%E6%9C%AC%E6%AC%A1%E4%BF%AE%E6%94%B9%E8%B7%AF%E5%BE%84%3C%2Ftext%3E%3C%2Fg%3E%3Cpath%20d%3D%22M170%2020%20V178%22%20stroke%3D%22%2394a3b8%22%20stroke-dasharray%3D%224%204%22%20opacity%3D%22.4%22%2F%3E%3Crect%20x%3D%2292%22%20y%3D%22189%22%20width%3D%2210%22%20height%3D%2210%22%20rx%3D%222%22%20fill%3D%22%2316a34a%22%20fill-opacity%3D%22.3%22%20stroke%3D%22%2316a34a%22%2F%3E%3Ctext%20x%3D%22108%22%20y%3D%22198%22%20font-size%3D%2210%22%20fill%3D%22currentColor%22%3E%E6%9C%AC%E6%AC%A1%E6%96%B0%E5%A2%9E%E7%9A%84%E6%98%A0%E5%B0%84%3C%2Ftext%3E%3C%2Fsvg%3E)

实际上，我们可以维护一个本次事务的修改记录，记录新建立的 PTE 及其资源所有权。

- 成功时，仅清除本次修改的 PTE 的临时标记。
- 失败时，逆序撤销映射并回收本次分配的资源。
- 已经存在且没有发生修改的页表不需要访问。

设整张页表共有 \(T\) 张页表页，本次新增 \(k\) 个页表项，则提交阶段的复杂度可以从O(512T)变为O(k)对于 `brk` 和 `mmap` 这样的连续区间操作，也可以直接记录修改的虚拟地址范围，再结合临时标记进行局部遍历，避免额外维护大量日志。



## 回收空闲的中间页页表

普通实现中，执行解除映射时，会释放用户数据页并清除对应的叶子 PTE，但是不会检查中间页表是否已经完全为空。

![img](data:image/svg+xml;charset=utf-8,%3Csvg%20font-family%3D%22-apple-system-body%2C%20ui-sans-serif%2C%20-apple-system%2C%20system-ui%2C%20%26quot%3BSegoe%20UI%26quot%3B%2C%20Helvetica%2C%20%26quot%3BApple%20Color%20Emoji%26quot%3B%2C%20Arial%2C%20sans-serif%2C%20%26quot%3BSegoe%20UI%20Emoji%26quot%3B%2C%20%26quot%3BSegoe%20UI%20Symbol%26quot%3B%22%20font-weight%3D%22400%22%20data-d-component%3D%22svg%22%20fill%3D%22currentColor%22%20style%3D%22color%3Argb(13%2C%2013%2C%2013)%22%20viewBox%3D%220%200%20340%20154%22%20width%3D%22100%25%22%20xmlns%3D%22http%3A%2F%2Fwww.w3.org%2F2000%2Fsvg%22%3E%3Cg%20transform%3D%22translate(0%2C0)%22%3E%3Ctext%20x%3D%2282%22%20y%3D%2215%22%20text-anchor%3D%22middle%22%20font-size%3D%2212%22%20font-weight%3D%22600%22%20fill%3D%22currentColor%22%3E%E5%BD%93%E5%89%8D%E5%AE%9E%E7%8E%B0%3C%2Ftext%3E%3Crect%20x%3D%2228%22%20y%3D%2231%22%20width%3D%22108%22%20height%3D%2228%22%20rx%3D%224%22%20stroke%3D%22%2364748b%22%20fill%3D%22%2364748b%22%20fill-opacity%3D%22.13%22%2F%3E%3Ctext%20x%3D%2282%22%20y%3D%2249%22%20text-anchor%3D%22middle%22%20font-size%3D%2211%22%20fill%3D%22currentColor%22%3E%E4%B8%8A%E4%B8%80%E7%BA%A7%E9%A1%B5%E8%A1%A8%3C%2Ftext%3E%3Cpath%20d%3D%22M82%2059%20V83%22%20stroke%3D%22%2364748b%22%20stroke-width%3D%221.5%22%2F%3E%3Crect%20x%3D%2212%22%20y%3D%2283%22%20width%3D%22140%22%20height%3D%2236%22%20rx%3D%224%22%20stroke%3D%22%23ca8a04%22%20fill%3D%22%23eab308%22%20fill-opacity%3D%22.1%22%2F%3E%3Crect%20x%3D%2220%22%20y%3D%2291%22%20width%3D%2215%22%20height%3D%2220%22%20fill%3D%22none%22%20stroke%3D%22%2394a3b8%22%2F%3E%3Ctext%20x%3D%2227.5%22%20y%3D%22105%22%20font-size%3D%2210%22%20fill%3D%22currentColor%22%20text-anchor%3D%22middle%22%3E0%3C%2Ftext%3E%3Crect%20x%3D%2238%22%20y%3D%2291%22%20width%3D%2215%22%20height%3D%2220%22%20fill%3D%22none%22%20stroke%3D%22%2394a3b8%22%2F%3E%3Ctext%20x%3D%2245.5%22%20y%3D%22105%22%20font-size%3D%2210%22%20fill%3D%22currentColor%22%20text-anchor%3D%22middle%22%3E0%3C%2Ftext%3E%3Crect%20x%3D%2256%22%20y%3D%2291%22%20width%3D%2215%22%20height%3D%2220%22%20fill%3D%22none%22%20stroke%3D%22%2394a3b8%22%2F%3E%3Ctext%20x%3D%2263.5%22%20y%3D%22105%22%20font-size%3D%2210%22%20fill%3D%22currentColor%22%20text-anchor%3D%22middle%22%3E0%3C%2Ftext%3E%3Crect%20x%3D%2274%22%20y%3D%2291%22%20width%3D%2215%22%20height%3D%2220%22%20fill%3D%22none%22%20stroke%3D%22%2394a3b8%22%2F%3E%3Ctext%20x%3D%2281.5%22%20y%3D%22105%22%20font-size%3D%2210%22%20fill%3D%22currentColor%22%20text-anchor%3D%22middle%22%3E0%3C%2Ftext%3E%3Crect%20x%3D%2292%22%20y%3D%2291%22%20width%3D%2215%22%20height%3D%2220%22%20fill%3D%22none%22%20stroke%3D%22%2394a3b8%22%2F%3E%3Ctext%20x%3D%2299.5%22%20y%3D%22105%22%20font-size%3D%2210%22%20fill%3D%22currentColor%22%20text-anchor%3D%22middle%22%3E0%3C%2Ftext%3E%3Crect%20x%3D%22110%22%20y%3D%2291%22%20width%3D%2215%22%20height%3D%2220%22%20fill%3D%22none%22%20stroke%3D%22%2394a3b8%22%2F%3E%3Ctext%20x%3D%22117.5%22%20y%3D%22105%22%20font-size%3D%2210%22%20fill%3D%22currentColor%22%20text-anchor%3D%22middle%22%3E0%3C%2Ftext%3E%3Crect%20x%3D%22128%22%20y%3D%2291%22%20width%3D%2215%22%20height%3D%2220%22%20fill%3D%22none%22%20stroke%3D%22%2394a3b8%22%2F%3E%3Ctext%20x%3D%22135.5%22%20y%3D%22105%22%20font-size%3D%2210%22%20fill%3D%22currentColor%22%20text-anchor%3D%22middle%22%3E0%3C%2Ftext%3E%3Ctext%20x%3D%2282%22%20y%3D%22139%22%20font-size%3D%2211%22%20text-anchor%3D%22middle%22%20fill%3D%22%23ca8a04%22%3E%E4%BB%8D%E5%8D%A0%E7%94%A8%204%20KiB%3C%2Ftext%3E%3C%2Fg%3E%3Cg%20transform%3D%22translate(172%2C0)%22%3E%3Ctext%20x%3D%2282%22%20y%3D%2215%22%20text-anchor%3D%22middle%22%20font-size%3D%2212%22%20font-weight%3D%22600%22%20fill%3D%22currentColor%22%3E%E4%BC%98%E5%8C%96%E5%90%8E%3C%2Ftext%3E%3Crect%20x%3D%2228%22%20y%3D%2231%22%20width%3D%22108%22%20height%3D%2228%22%20rx%3D%224%22%20stroke%3D%22%2364748b%22%20fill%3D%22%2364748b%22%20fill-opacity%3D%22.13%22%2F%3E%3Ctext%20x%3D%2282%22%20y%3D%2249%22%20text-anchor%3D%22middle%22%20font-size%3D%2211%22%20fill%3D%22currentColor%22%3E%E4%B8%8A%E4%B8%80%E7%BA%A7%E9%A1%B5%E8%A1%A8%3C%2Ftext%3E%3Cpath%20d%3D%22M82%2059%20V78%22%20stroke%3D%22%2394a3b8%22%20stroke-dasharray%3D%224%203%22%2F%3E%3Crect%20x%3D%2212%22%20y%3D%2283%22%20width%3D%22140%22%20height%3D%2236%22%20rx%3D%224%22%20stroke%3D%22%2316a34a%22%20stroke-dasharray%3D%224%203%22%20fill%3D%22%2316a34a%22%20fill-opacity%3D%22.06%22%2F%3E%3Ctext%20x%3D%2282%22%20y%3D%22105%22%20font-size%3D%2212%22%20text-anchor%3D%22middle%22%20fill%3D%22%2316a34a%22%3E%E5%B7%B2%E9%87%8A%E6%94%BE%3C%2Ftext%3E%3Ctext%20x%3D%2282%22%20y%3D%22139%22%20font-size%3D%2211%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%3E%E7%88%B6%20PTE%20%E6%B8%85%E9%9B%B6%3C%2Ftext%3E%3C%2Fg%3E%3C%2Fsvg%3E)

如果进程反复在不同虚拟地址执行 `mmap` 和 `munmap`，就可能留下大量空页表，直到整个进程的页表被销毁才会释放。

我们可以为每张页表维护一个有效 PTE 数量：

```c
uint16 valid_count;
```

建立映射时增加计数，解除映射时减少计数。当计数变为 0 时，就可以解除父级映射，在完成必要的 TLB 同步后释放这张页表，并继续向上检查。这样不仅能及时回收内存，还不需要每次解除映射都检查全部 512 个 PTE。



## lazy allocation

作为如此经典的操作系统设计，一个操作系统怎么能不实现lazy allocation呢。惰性分配的实现思路是：执行 `brk` 或 `mmap` 时只登记合法的虚拟地址范围，不立即分配物理页；等用户真正访问该地址并触发 Page Fault 时，再完成物理页分配。

这样可以降低系统调用延迟、减少物理内存占用，以及避免无意义的物理页清零。

这个设计这里就不展开了。



## mmap相邻区间合并

在 `uvm_mmap()` 中，通过 `join_prev` 和 `join_next` 判断新区间能否与前后相邻区间合并。

![img](data:image/svg+xml;charset=utf-8,%3Csvg%20font-family%3D%22-apple-system-body%2C%20ui-sans-serif%2C%20-apple-system%2C%20system-ui%2C%20%26quot%3BSegoe%20UI%26quot%3B%2C%20Helvetica%2C%20%26quot%3BApple%20Color%20Emoji%26quot%3B%2C%20Arial%2C%20sans-serif%2C%20%26quot%3BSegoe%20UI%20Emoji%26quot%3B%2C%20%26quot%3BSegoe%20UI%20Symbol%26quot%3B%22%20font-weight%3D%22400%22%20data-d-component%3D%22svg%22%20fill%3D%22currentColor%22%20style%3D%22color%3Argb(13%2C%2013%2C%2013)%22%20viewBox%3D%220%200%20340%20117%22%20width%3D%22100%25%22%20xmlns%3D%22http%3A%2F%2Fwww.w3.org%2F2000%2Fsvg%22%3E%3Crect%20x%3D%228%22%20y%3D%225%22%20width%3D%22324%22%20height%3D%2234%22%20rx%3D%224%22%20fill%3D%22none%22%20stroke%3D%22%2394a3b8%22%2F%3E%3Crect%20x%3D%228%22%20y%3D%225%22%20width%3D%22108%22%20height%3D%2234%22%20rx%3D%223%22%20fill%3D%22%2364748b%22%20fill-opacity%3D%22.24%22%20stroke%3D%22%2364748b%22%2F%3E%3Crect%20x%3D%22116%22%20y%3D%225%22%20width%3D%22108%22%20height%3D%2234%22%20fill%3D%22%2316a34a%22%20fill-opacity%3D%22.18%22%20stroke%3D%22%2316a34a%22%2F%3E%3Crect%20x%3D%22224%22%20y%3D%225%22%20width%3D%22108%22%20height%3D%2234%22%20rx%3D%223%22%20fill%3D%22%2364748b%22%20fill-opacity%3D%22.24%22%20stroke%3D%22%2364748b%22%2F%3E%3Ctext%20x%3D%2262%22%20y%3D%2219%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%20font-size%3D%2210%22%3E%E5%8C%BA%E9%97%B4%20A%3C%2Ftext%3E%3Ctext%20x%3D%2262%22%20y%3D%2231%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%20font-size%3D%2210%22%3ERW%3C%2Ftext%3E%3Ctext%20x%3D%22170%22%20y%3D%2219%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%20font-size%3D%2210%22%3E%E6%96%B0%E5%8C%BA%E9%97%B4%3C%2Ftext%3E%3Ctext%20x%3D%22170%22%20y%3D%2231%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%20font-size%3D%2210%22%3ERW%3C%2Ftext%3E%3Ctext%20x%3D%22278%22%20y%3D%2219%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%20font-size%3D%2210%22%3E%E5%8C%BA%E9%97%B4%20B%3C%2Ftext%3E%3Ctext%20x%3D%22278%22%20y%3D%2231%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%20font-size%3D%2210%22%3ERW%3C%2Ftext%3E%3Cpath%20d%3D%22M170%2043%20V65%20M165%2060%20L170%2065%20L175%2060%22%20stroke%3D%22currentColor%22%20fill%3D%22none%22%20opacity%3D%22.6%22%2F%3E%3Crect%20x%3D%228%22%20y%3D%2273%22%20width%3D%22324%22%20height%3D%2234%22%20rx%3D%224%22%20fill%3D%22%2316a34a%22%20fill-opacity%3D%22.15%22%20stroke%3D%22%2316a34a%22%2F%3E%3Ctext%20x%3D%22170%22%20y%3D%2294%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%20font-size%3D%2212%22%3E%E5%90%88%E5%B9%B6%E4%B8%BA%E4%B8%80%E4%B8%AA%20mmap%20%E8%8A%82%E7%82%B9%EF%BC%88RW%EF%BC%89%3C%2Ftext%3E%3C%2Fsvg%3E)

对于权限相同且虚拟地址连续的节点就可以合并成一个节点。

这一设计的意义不仅是减少管理结构的内存占用，还能减少后续 `mmap` 和 `munmap` 查找区间时的遍历次数。

而且 mmap 节点池最多只有 256 个节点，因此合并能够降低节点池提前耗尽的概率。



## 减少内存映射时的重复页表遍历

普通方案中， `stage_range()` 每分配一个页面，就调用一次 `vm_stage_page()`，后者又从根页表开始执行 `walk()`。

但是实际上，对于一次映射，连续的许多虚拟页面实际上位于同一张末级页表中。

![img](data:image/svg+xml;charset=utf-8,%3Csvg%20font-family%3D%22-apple-system-body%2C%20ui-sans-serif%2C%20-apple-system%2C%20system-ui%2C%20%26quot%3BSegoe%20UI%26quot%3B%2C%20Helvetica%2C%20%26quot%3BApple%20Color%20Emoji%26quot%3B%2C%20Arial%2C%20sans-serif%2C%20%26quot%3BSegoe%20UI%20Emoji%26quot%3B%2C%20%26quot%3BSegoe%20UI%20Symbol%26quot%3B%22%20font-weight%3D%22400%22%20data-d-component%3D%22svg%22%20fill%3D%22currentColor%22%20style%3D%22color%3Argb(13%2C%2013%2C%2013)%22%20viewBox%3D%220%200%20340%20181%22%20width%3D%22100%25%22%20xmlns%3D%22http%3A%2F%2Fwww.w3.org%2F2000%2Fsvg%22%3E%3Crect%20x%3D%22110%22%20y%3D%225%22%20width%3D%22120%22%20height%3D%2228%22%20rx%3D%224%22%20fill%3D%22%2364748b%22%20fill-opacity%3D%22.13%22%20stroke%3D%22%2364748b%22%2F%3E%3Ctext%20x%3D%22170%22%20y%3D%2223%22%20font-size%3D%2211%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%3E%E4%BA%8C%E7%BA%A7%E9%A1%B5%E8%A1%A8%EF%BC%88%E6%A0%B9%EF%BC%89%3C%2Ftext%3E%3Cpath%20d%3D%22M170%2033%20V47%22%20stroke%3D%22currentColor%22%20opacity%3D%22.5%22%2F%3E%3Crect%20x%3D%22110%22%20y%3D%2248%22%20width%3D%22120%22%20height%3D%2228%22%20rx%3D%224%22%20fill%3D%22%2364748b%22%20fill-opacity%3D%22.13%22%20stroke%3D%22%2364748b%22%2F%3E%3Ctext%20x%3D%22170%22%20y%3D%2266%22%20font-size%3D%2211%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%3E%E4%B8%80%E7%BA%A7%E9%A1%B5%E8%A1%A8%3C%2Ftext%3E%3Cpath%20d%3D%22M170%2076%20V90%22%20stroke%3D%22currentColor%22%20opacity%3D%22.5%22%2F%3E%3Crect%20x%3D%2212%22%20y%3D%2291%22%20width%3D%22316%22%20height%3D%2246%22%20rx%3D%224%22%20fill%3D%22%2316a34a%22%20fill-opacity%3D%22.06%22%20stroke%3D%22%2316a34a%22%2F%3E%3Crect%20x%3D%2219%22%20y%3D%22100%22%20width%3D%2240%22%20height%3D%2228%22%20rx%3D%222%22%20fill%3D%22%2316a34a%22%20fill-opacity%3D%22.17%22%20stroke%3D%22%2316a34a%22%2F%3E%3Ctext%20x%3D%2239%22%20y%3D%22118%22%20font-size%3D%2210%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%3E0%3C%2Ftext%3E%3Crect%20x%3D%2264%22%20y%3D%22100%22%20width%3D%2240%22%20height%3D%2228%22%20rx%3D%222%22%20fill%3D%22%2316a34a%22%20fill-opacity%3D%22.17%22%20stroke%3D%22%2316a34a%22%2F%3E%3Ctext%20x%3D%2284%22%20y%3D%22118%22%20font-size%3D%2210%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%3E1%3C%2Ftext%3E%3Crect%20x%3D%22109%22%20y%3D%22100%22%20width%3D%2240%22%20height%3D%2228%22%20rx%3D%222%22%20fill%3D%22%2316a34a%22%20fill-opacity%3D%22.17%22%20stroke%3D%22%2316a34a%22%2F%3E%3Ctext%20x%3D%22129%22%20y%3D%22118%22%20font-size%3D%2210%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%3E2%3C%2Ftext%3E%3Crect%20x%3D%22154%22%20y%3D%22100%22%20width%3D%2240%22%20height%3D%2228%22%20rx%3D%222%22%20fill%3D%22%2316a34a%22%20fill-opacity%3D%22.17%22%20stroke%3D%22%2316a34a%22%2F%3E%3Ctext%20x%3D%22174%22%20y%3D%22118%22%20font-size%3D%2210%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%3E3%3C%2Ftext%3E%3Crect%20x%3D%22199%22%20y%3D%22100%22%20width%3D%2240%22%20height%3D%2228%22%20rx%3D%222%22%20fill%3D%22%2316a34a%22%20fill-opacity%3D%22.17%22%20stroke%3D%22%2316a34a%22%2F%3E%3Ctext%20x%3D%22219%22%20y%3D%22118%22%20font-size%3D%2210%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%3E4%3C%2Ftext%3E%3Crect%20x%3D%22244%22%20y%3D%22100%22%20width%3D%2240%22%20height%3D%2228%22%20rx%3D%222%22%20fill%3D%22%2316a34a%22%20fill-opacity%3D%22.17%22%20stroke%3D%22%2316a34a%22%2F%3E%3Ctext%20x%3D%22264%22%20y%3D%22118%22%20font-size%3D%2210%22%20text-anchor%3D%22middle%22%20fill%3D%22currentColor%22%3E5%3C%2Ftext%3E%3Ctext%20x%3D%22306%22%20y%3D%22118%22%20font-size%3D%2214%22%20fill%3D%22currentColor%22%20text-anchor%3D%22middle%22%3E%E2%80%A6%3C%2Ftext%3E%3Ctext%20x%3D%22170%22%20y%3D%22154%22%20text-anchor%3D%22middle%22%20font-size%3D%2211%22%20fill%3D%22currentColor%22%3E%E7%9B%B4%E6%8E%A5%E8%BF%9E%E7%BB%AD%E8%AE%BF%E9%97%AE%E6%9C%AB%E7%BA%A7%20PTE%3C%2Ftext%3E%3Ctext%20x%3D%22170%22%20y%3D%22172%22%20text-anchor%3D%22middle%22%20font-size%3D%2210%22%20fill%3D%22%2316a34a%22%3E%E8%B7%A8%E8%B6%8A%202%20MiB%20%E8%BE%B9%E7%95%8C%E6%97%B6%E5%86%8D%E9%87%8D%E6%96%B0%20walk%3C%2Ftext%3E%3C%2Fsvg%3E)

所以我们可以缓存当前末级页表的地址，然后连续填写其中的 PTE，只有跨越末级页表的边界时才重新遍历。

同时这个优化也可以应用到 `uvm_copy_pgtbl()`、`vm_unmappages()` 等函数中。

















































