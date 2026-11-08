#ifndef MAIN_H
#define MAIN_H

#include "Main.decl.h"
class Main: public CBase_Main {

 public:
  int num_chares;
  int iterations;
  int nresponses;

  Main(CkArgMsg* m);
  Main(CkMigrateMessage* m) :CBase_Main(m){}
  void terminate();
  void startMeshGeneration();
  void totalWorkUnits(int total);
  void meshReport(int n, double *v);
  void countReport(int n, double *v);

  double leaves, interior;  // from meshReport, checked in countReport
};

#endif
