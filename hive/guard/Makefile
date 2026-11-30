# Minimal Makefile for the wrapper.
# Adjust LIBS depending on distro. Common combos:
#   Ubuntu/Debian: -lrocksdb -lz -lbz2 -lsnappy -llz4 -lzstd -lm -lpthread -ldl -lssl -lcrypto
#   MariaDB: -lmariadb (or -lmysqlclient on some systems)
#
#   may need pkg-config to resolve exact flags:
#   rocksdb: pkg-config --libs rocksdb
#   mariadb: mariadb_config --cflags --libs

# Minimal Makefile for the wrapper.

ifneq ($(shell pkg-config --modversion raft),0.22.1)
  $(error "Stage 0 adapter requires installed C libraft 0.22.1")
endif

CC   := gcc
CXX  := g++

# ---- BRPC / BRAFT paths ----
BRPC_ROOT  := /usr/local
RAFT_ROOT := /usr/local

BRPC_INC   := $(BRPC_ROOT)/include
BRPC_LIB   := $(BRPC_ROOT)/lib

RAFT_INC  := $(RAFT_ROOT)/include
RAFT_LIB  := $(RAFT_ROOT)/lib

UV_INC := /usr/include
UV_LIB := /usr/lib

# ---- Protobuf ----
#PROTO_SRCS := hive_guard_raft.proto
#PROTO_GEN  := $(PROTO_SRCS:.proto=.pb.cc)
#PROTO_HDRS := $(PROTO_SRCS:.proto=.pb.h)

# ---- Sources ----
LOCAL_SRCS_C := $(sort $(wildcard *.c))
COMMON_SRCS_C := ../common/hive_common_sql.c ../common/hive_common_sock.c ../common/hive_common_config.c ../common/hive_common_sql_policy.c

SRCS_C := $(LOCAL_SRCS_C) $(COMMON_SRCS_C)
LINK_SRCS_C := $(LOCAL_SRCS_C) $(COMMON_SRCS_C)
#SRCS_CC := hive_guard_raft_rpc.cc \
#           hive_guard_raft_statemachine.cc \
#           hive_guard_raft.cc \
#           $(PROTO_GEN)

OBJS_C  := $(SRCS_C:.c=.o)
LINK_OBJS_C := $(LINK_SRCS_C:.c=.o)
#OBJS_CC := $(SRCS_CC:.cc=.o)
OBJS    := $(OBJS_C) $(OBJS_CC)
LINK_OBJS := $(LINK_OBJS_C) $(OBJS_CC)

MAIN := hive_guard

.DEFAULT_GOAL := all

# Ensure proto headers exist before compiling anything that might include them
$(OBJS): $(PROTO_HDRS)

# ---- Flags ----
CSTD    = -std=gnu11
WARN    = -Wall -Wextra
DEBUG   = -g
OPT     = -O2
INCS    = -I../ \
          -I$(BRPC_INC) \
          -I$(RAFT_INC) \
          -I$(UV_INC)

CFLAGS   = $(CSTD) $(WARN) $(DEBUG) $(OPT) $(INCS)
CXXFLAGS = $(WARN) $(DEBUG) $(OPT) $(INCS) -std=gnu++17

# Library search paths for linker
LDFLAGS  += -L$(BRPC_LIB) -L$(RAFT_LIB) -L$(UV_LIB)

LDLIBS   = -lbrpc -lraft -luv -lgflags -lssl -lcrypto -lm -lpthread -ldl -lerasurecode -lrocksdb -lprotobuf

# ---- MariaDB / MySQL flags ----
MYSQL_CONFIG := $(shell command -v mysql_config 2>/dev/null)
ifeq ($(MYSQL_CONFIG),)
  $(error "mysql_config not found. Please install libmariadb-dev or libmysqlclient-dev.")
else
  CFLAGS   += $(shell $(MYSQL_CONFIG) --cflags)
 # CXXFLAGS += $(shell $(MYSQL_CONFIG) --cflags)
  LDLIBS   += $(shell $(MYSQL_CONFIG) --libs) -lcrypto
endif

# Additional libs (deprecated at present)
LIBS :=  -lleveldb  

# ---- Build ----
all: $(OBJS) $(MAIN)

$(MAIN): $(LINK_OBJS)
	$(CXX) -o $@ $(LINK_OBJS) $(LDFLAGS) $(LDLIBS)

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

%.o: %.cc
	$(CXX) $(CXXFLAGS) -c $< -o $@

%.pb.cc %.pb.h: %.proto
	protoc --cpp_out=. $<

clean:
	rm -f $(OBJS) $(MAIN)

.PHONY: test-config test-raft-codec test-metadata-txn
test-config: $(MAIN)
	HIVE_GUARD_BINARY="$(CURDIR)/$(MAIN)" bash tests/run_config_tests.sh

test-raft-codec:
	bash tests/run_raft_codec_tests.sh

test-metadata-txn:
	bash tests/run_metadata_txn_tests.sh

.PHONY: test-raft-integration
test-raft-integration: $(MAIN)
	bash tests/run_raft_integration_tests.sh

.PHONY: test-cluster
test-cluster: $(MAIN)
	bash tests/run_cluster_tests.sh

.PHONY: test-metadata-routing
test-metadata-routing: $(MAIN)
	bash tests/run_metadata_routing_tests.sh

.PHONY: test-snapshots
test-snapshots: $(MAIN)
	bash tests/run_snapshot_tests.sh

.PHONY: test-allocation
test-allocation: $(MAIN)
	bash tests/run_allocation_tests.sh

.PHONY: test-stage0
test-stage0:
	python3 tests/run_stage0_tests.py $(STAGE0_ARGS)

.PHONY: test-fs-codec
test-fs-codec:
	bash tests/run_fs_codec_tests.sh

.PHONY: test-fs-graph test-fs-recovery
test-fs-graph:
	bash tests/run_fs_graph_tests.sh

test-fs-recovery: $(MAIN)
	bash tests/run_fs_recovery_tests.sh

.PHONY: test-fs-volume
test-fs-volume: $(MAIN)
	bash tests/run_fs_volume_tests.sh

.PHONY: test-fs-read
test-fs-read: $(MAIN)
	bash tests/run_fs_read_tests.sh

.PHONY: test-fs-create
test-fs-create: $(MAIN)
	bash tests/run_fs_create_tests.sh

.PHONY: test-fs-special
test-fs-special: $(MAIN)
	bash tests/run_fs_special_tests.sh

.PHONY: test-fs-namespace
test-fs-namespace: $(MAIN)
	bash tests/run_fs_namespace_tests.sh

.PHONY: test-fs-lifecycle
test-fs-lifecycle:
	bash tests/run_fs_lifecycle_tests.sh

.PHONY: test-stage1
test-stage1:
	python3 tests/run_stage1_tests.py $(STAGE1_ARGS)
