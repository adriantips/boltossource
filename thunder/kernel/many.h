// A PC can have several of the same controller, and these drivers were written for one. So each driver is compiled
// once per controller, with its own everything. NTH says which copy this is, many.c sends calls to the right one.
#pragma once
#define MANY 4
#define TH_PASTE(k, n) c##k##_##n
#define TH_NAME(k, n) TH_PASTE(k, n)
#define MINE(n) TH_NAME(NTH, n)
struct pci_dev;
int pci_list(struct pci_dev *o, int n), pci_nth(int cls, int sub, int nth, struct pci_dev *o);
