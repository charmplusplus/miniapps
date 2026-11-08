-include ../../common.mk
# Override on the command line: make CHARMHOME=/path/to/charm/build
CHARMHOME = ../../..
CHARMC = $(CHARMHOME)/bin/charmc -I.
CXX=$(CHARMC)

OPTS ?= -O3
CXXFLAGS += -DAMR_REVISION=$(REVNUM) $(OPTS)

OBJS = OctIndex.o Advection.o Main.o 

all: advection

advection: $(OBJS)
	$(CHARMC) $(CXXFLAGS) $(LDFLAGS) -language charm++ -o $@ $^ -module CommonLBs -module DistributedLB

Advection.decl.h Main.decl.h: advection.ci.stamp
advection.ci.stamp: advection.ci
	$(CHARMC) $<
	touch $@

Advection.o: Advection.C Advection.h OctIndex.h Main.decl.h Advection.decl.h
Main.o: Main.C Advection.h OctIndex.h Main.decl.h Advection.decl.h
OctIndex.o: OctIndex.C OctIndex.h Advection.decl.h

# max_depth 4, 16^3 zones per block, 200 iterations, load balancing every 9,
# a 64^3 base grid: the sphere moves far enough that blocks are both inserted
# (refinement) and destroyed (coarsening). Each run checks its mesh and block
# count; the 4-PE runs must also match the 1-PE run's mesh and solution.
AMR_IN = 4 16 200 9 64
test: all
	$(call run, +p1 ./advection -watchdog 120 -write-check amr-ref.chk $(AMR_IN))
	$(call run, +p4 ./advection -watchdog 120 -expect-check amr-ref.chk $(AMR_IN) +balancer DistributedLB)
	$(call run, +p4 ./advection -watchdog 120 -expect-check amr-ref.chk -place random $(AMR_IN) +balancer RotateLB)
	$(call run, +p4 ./advection -watchdog 120 -expect-check amr-ref.chk -place onepe $(AMR_IN) +balancer RotateLB)
	$(call run, +p4 ./advection -watchdog 120 -expect-check amr-ref.chk -place random -hop 1 $(AMR_IN))
	$(call run, +p4 ./advection -watchdog 120 -expect-check amr-ref.chk -hop 2 $(AMR_IN) +balancer DistributedLB)

# Known failure: not a supported use (charm #4195). An AtSync element must not
# call migrateMe between AtSync and ResumeFromSync, nor until every PE has
# resumed from the step. Here blocks that resumed early hop to a PE still in a
# centralized step (RotateLB). Without the #4195 fix that PE's balancer counts
# the arrival as an ordered one and never resumes (hang; the watchdog prints
# every block's state and aborts). With the fix the hopped block joins that
# PE's AtSync barrier, gets a second ResumeFromSync and runs an iteration twice
# (Advection.C assert or hang). migrateMe between steps is supported: the -hop
# runs without a balancer or with DistributedLB in `test` cover it.
test-known-failures: all
	$(call run, +p1 ./advection -watchdog 120 -write-check amr-ref.chk $(AMR_IN))
	$(call run, +p4 ./advection -watchdog 60 -expect-check amr-ref.chk -place random -hop 5 $(AMR_IN) +balancer RotateLB)

clean:
	rm -f *.decl.h *.def.h conv-host *.o advection charmrun advection.ci.stamp amr-ref.chk

bgtest: all
	./charmrun advection +p4 10 +x2 +y2 +z2
