# HiveFS

### Modern storage. Simplified management. Built for the future.


**Designed by a storage engineer, for storage engineers.**


> 🟡 **Active development — November 2026. Not yet production-ready.**
>
> Current development focuses on metadata, content-addressed storage, client caching, data protection, and integration between system components.


## What is HiveFS?

HiveFS is a distributed, software-defined storage platform and clustered filesystem designed to make storing, sharing, protecting, and managing data easier.

Imagine combining the storage inside many computers into one large storage system. Other computers can use that storage as though it were their own, without needing to know where their files physically live. Now imagine doing it with a high-speed kernel module instead of a network protocol. Take all the storage from your clients
and simply move it to where it belongs: easy to manage, purpose-built storage appliances.

Whether you manage a handful of servers or an entire data center, the goal is the same: **make storage simpler, smarter, and easier to manage.**

## HiveFS at a Glance

The computers that use storage (clients) and the computers that provide storage (the Hive) are separate. Each Linux client runs a kernel module and its own Hi-Command service. Each storage node runs Hive Guard and contributes its internal off-the-shelf storage.

```mermaid
flowchart TB
    subgraph Clients["CLIENTS — Computers Using Storage"]
        direction LR
        subgraph C1["Linux Client 1"]
            A1["Applications"] <--> K1["HiveFS Kernel Module"]
            K1 <--> H1["Hi-Command"]
        end
        subgraph C2["Linux Client 2"]
            A2["Applications"] <--> K2["HiveFS Kernel Module"]
            K2 <--> H2["Hi-Command"]
        end
    end
    NET["Secure High-Speed Network"]
    subgraph Hive["THE HIVE — Distributed Storage Cluster"]
        direction LR
        subgraph SN1["Storage Node 1"]
            G1["Hive Guard"] <--> S1["SSD Storage"]
        end
        subgraph SN2["Storage Node 2"]
            G2["Hive Guard"] <--> S2["SSD Storage"]
        end
        subgraph SN3["Storage Node N"]
            G3["Hive Guard"] <--> S3["SSD Storage"]
        end
        G1 <--> G2
        G2 <--> G3
        G3 <--> G1
    end
    H1 <--> NET
    H2 <--> NET
    NET <--> G1
    NET <--> G2
    NET <--> G3
    style Hive fill:#fef3c7,color:#000,stroke:#a16207
    style Clients fill:#dbeafe,color:#000,stroke:#2563eb
    style NET fill:#64748b,color:#fff
```

| Component | What it does |
|---|---|
| **The Hive** | Storage nodes working together as one distributed storage system. |
| **Storage Node (SN)** | Contributes its internal storage capacity to the Hive. |
| **Hive Guard (`hive_guard`)** | Manages storage, protection, metadata and communication on each storage node. |
| **HiveFS Kernel Module** | Lets Linux applications access distributed files as though they were local. |
| **Hi-Command** | Client-side userspace service connecting the kernel module to Hive Guard and coordinating data transfers. |
| **Management GUI** | Centralized administration and monitoring. |
| **HoneyComb** | Planned gateway for standard file, block and object storage protocols. |

## Why Was HiveFS Created?

I began this journey simply by looking at how to reduce the copies of data, and then, realizing the problem was really in the filesystem, HiveFS was born to be easy.
Traditional storage administration often involves managing many layers of infrastructure. HiveFS was designed around a simple question: **Why should managing storage require so much work?**

### Storage Without Unnecessary Layers

HiveFS is inherently virtualized. Administrators create filesystems, assign capacity limits and control access. HiveFS handles the underlying allocation. Traditional storage pools, LUNs and volume groups are not required as separate provisioning layers for native access.

```mermaid
flowchart LR
    subgraph Traditional["Traditional Storage Example"]
        direction TB
        A["Physical Disks"] --> B["RAID Groups"] --> C["Storage Pools"] --> D["LUNs"] --> E["Volume Groups"] --> F["Logical Volumes"] --> G["Filesystems"] --> H["Backups"] --> I["Versioned Archives"]
    end
    subgraph Modern["HiveFS"]
        direction TB
        J["Physical SSDs"] --> K["The Hive"] --> L["Virtual Filesystems"]
    end
    style Modern fill:#fef3c7,color:#000,stroke:#ca8a04
    style Traditional fill:#e2e8f0,color:#000
    style J fill:#22c55e,color:#000
```

This illustrates a traditional layered deployment; not every competing storage system requires all these layers.

### Separate Storage From Computing

Storage nodes provide capacity and protect data. Clients use that storage. Both can grow independently.

### Manage Storage Visually

A centralized graphical interface is designed to let administrators create filesystems, manage permissions, monitor capacity and investigate problems without memorizing hundreds of commands.

### Intelligent Automation and AI

HiveFS aims to identify problems and, whenever safely possible, resolve them automatically. Intelligent monitoring, automated maintenance, capacity management and AI-assisted troubleshooting are intended to reduce repetitive work, not replace administrators.

## What Makes HiveFS Different?

| Feature | What it means |
|---|---|
| Software-defined storage | Use standard server hardware. |
| Clustered filesystem | Access distributed storage directly. |
| Storage virtualization | Separate filesystems from physical disks. |
| Global namespace | Manage filesystems through one unified directory structure. |
| Private and shared filesystems | Control what each client can access. |
| File versioning | Recover previous versions of individual files. |
| File tagging | Label important historical versions. |
| Deduplication | Avoid storing unnecessary copies of identical data. |
| Content-addressed storage (CAS) | Identify stored content by what it contains. |
| Built-in data protection | Protect against storage-node failures using erasure coding. |
| Flexible capacity management | Manage filesystem, user and group quotas. |
| Centralized management | Monitor and manage storage visually. |
| Integrated security | Authenticate systems and protect communications. |
| Intelligent automation | Reduce manual maintenance and troubleshooting. |

These are architectural capabilities and goals, not a claim that every feature is production-ready.

## One Hive, Many Filesystems

HiveFS is designed around a single global namespace, while allowing each client to see its own private and shared filesystems. A shared directory can appear in different locations on different computers without duplicating its underlying data. To make a new vol, you create it under the global namespace's "shared" or "private host" directory. If you then want to add any private or shared data under that new vol, you could link it as a sub-dir. Easy. You can link private files under a shared dir, but the owner's vol must give permission to view or edit them.

```mermaid
flowchart TB
    subgraph Clients["What Clients See"]
        direction LR
        C1["Database Server<br/>/database<br/>/shared"]
        C2["Application Server<br/>/applications<br/>/shared"]
        C3["Development Server<br/>/development<br/>/shared"]
    end
    subgraph Namespace["HiveFS Global Namespace"]
        ROOT["/"] --- DB["Database"]
        ROOT --- APP["Applications"]
        ROOT --- DEV["Development"]
        ROOT --- SHARE["Shared Data"]
    end
    C1 --> DB & SHARE
    C2 --> APP & SHARE
    C3 --> DEV & SHARE
    DB & APP & DEV & SHARE --> HIVE["THE HIVE<br/>Unified Physical Storage"]
    style HIVE fill:#eab308,color:#000,stroke:#a16207
    style SHARE fill:#22c55e,color:#000
    style Clients fill:#dbeafe,color:#000
    style Namespace fill:#f1f5f9,color:#000
```

**Administrators manage filesystems, not the physical storage structures underneath them.**

## Who Is HiveFS For?

HiveFS is designed to scale from home labs and small businesses to enterprise data centers, research environments, virtualization platforms and private or public clouds. It must have 4 nodes to start a quorum, with a least 1TB per node (up to 3PB/node with current density systems). It will run on VMs or containers with access to physical disk. SSD is highly recommended as its performance profiles are purpose-built for SSD.

### Built for Modern SSD Storage

Many traditional storage systems were designed around mechanical hard drives. HiveFS instead uses a key-value (KV) storage approach designed around modern flash storage. Its goals include reducing unnecessary writes and write amplification, improving storage efficiency, supporting deduplication and helping extend SSD lifespan. These benefits require performance and endurance testing to quantify. Future SSD projects are looking to put modern-day KVs directly on SSD storage, and HiveFS is designed specifically for those future realities.

## Cloud-Ready by Design

HiveFS is intended to operate on physical servers, virtual machines, containers or a mixture of all, without being tied to a particular hardware manufacturer or cloud provider. Kubernetes is not required for the core storage system's clustering capabilites. It uses it's own clustering protocol and can run on any cloud or virtual environment.

### Direct, High-Speed Filesystem Access

The native Linux kernel module lets applications work with files that are physically stored elsewhere. Local caching is designed to improve performance, while the Hive provides capacity and protection. Other filesystems are designed to write to local disk. HiveFS turns that upside down. It tricks the local kernel into believeing there's a disk present, but the storage it's using has no directory hierarchy. It's only a small local cache that makes reads and writes very fast, while the actual data is being sync'd remotely to the hive. And since HiveFS uses erasure coding instead of just traditional de-dupe, if there are 5 clients which all have the same file in private dirs, only one copy of that file is actually stored. However, each file is split into 6 stripes that are stored across nodes for redundancy. Just as with a RAID system, a HiveFS vol can survive two node failures and still work.

### Independent Scaling

```mermaid
flowchart LR
    subgraph Before["Existing Hive"]
        direction TB
        A["Storage Node"] <--> B["Storage Node"]
        B <--> C["Storage Node"]
    end
    NEW["Add a Storage Node<br/>with Internal SSDs"]
    subgraph After["Expanded Hive"]
        direction TB
        D["Storage Node"] <--> E["Storage Node"]
        E <--> F["Storage Node"]
        F <--> G["New Storage Node"]
    end
    Before --> NEW --> After
    style Before fill:#fef3c7,color:#000,stroke:#ca8a04
    style After fill:#fef3c7,color:#000,stroke:#ca8a04
    style G fill:#22c55e,color:#000
    style NEW fill:#2563eb,color:#fff
```

| Need | Solution |
|---|---|
| More storage | Add storage nodes. |
| More computing power | Add clients. |
| More filesystems | Create virtual filesystems. |
| More shared storage | Share filesystem branches. |
| More filesystem capacity | Adjust quotas. |

Virtualization support is an important design goal. To that end, other virtual filesystems say you can either thin provision or thick provision--but not both! HiveFS says virtual vols (or filesystems) are up to the storage person to manage because they're more intelligent than a machine. If you wish to think provision by increasing a quota over the size available, that's find. If you with to thich provision by keeping all quotas within what the system has available, that's also fine. Either way, the system will track capacity and let you know when you'll run out of storage both on quotas and on the global level. 

**Note on Cluster Size:** The diagrams illustrate HiveFS's scaling capabilities, not its minimum supported cluster sizes.

- **Single Node — Testing Only:** A single-node mode is available for development and testing. This configuration is not recommended for production because it provides no protection against storage-node failure.
- **Four Nodes — Minimum Cluster Configuration:** Four storage nodes are required to initialize normal cluster services. This configuration is designed to tolerate a single storage-node failure.
- **Six or More Nodes — Full Data Protection:** A minimum of six storage nodes enables full 4+2 erasure coding protection, allowing properly distributed data to withstand two simultaneous storage-node failures.

Additional storage nodes can be added to increase available capacity and aggregate performance.

## Beyond Traditional Storage

### File Versioning and Tagging

HiveFS is designed to retain previous versions of individual files without requiring an entire filesystem to be restored or backup copies and archives to be retained. Unchanged data can be reused rather than unnecessarily duplicated. Important versions can be tagged with meaningful names.

```mermaid
flowchart LR
    F["MyDocument.txt"] --> V1["Version 1<br/>Original"] --> V2["Version 2<br/>Edited"] --> V3["Version 3<br/>Approved"] --> V4["Version 4<br/>Current"]
    V3 --- TAG["Tag: Approved Release"]
    style V4 fill:#22c55e,color:#000
    style TAG fill:#eab308,color:#000
```

Tags can also be used instead of directories to segragate files into any type of system needed, much like multimedia tags. You can tag files by department, by year, by owner. There's any number of ways your users can arrange their files because tagging isn't restricted to specific types.

### Integrated Data Protection

HiveFS is designed around distributed 4+2 erasure coding, which stores data and additional recovery information across storage nodes. Versioning, deduplication and automated maintenance complement this protection. Independent backups and disaster recovery remain important, but aren't like traditional backups and archives. HiveFS can act as its own ransomware-recovery system. It can be its own backup. It can even keep snapshots or replication copies at remote locations. Why keep multiple external copies when that can be part of the filesystem's job? 

### HoneyComb — Universal Storage Access

HoneyComb is a planned installable appliance image that joins the Hive as a client and acts as a storage gateway for systems without a native HiveFS driver.

| Storage type | Potential protocols |
|---|---|
| File | NFS, SMB, WebDAV |
| Object | S3-compatible services |
| Block | iSCSI and other Linux-supported block services |

Linux is the primary development platform. Native Windows support is also planned.

### The Complete HiveFS Ecosystem

```mermaid
flowchart TB
    subgraph Access["Storage Consumers"]
        direction LR
        L["Linux Servers"]
        W["Windows Servers"]
        VM["Linux Virtual Machines"]
        APP["Applications"]
        OBJ["Object Storage Clients"]
    end
    subgraph Connectivity["Storage Access"]
        direction LR
        NATIVE["Native HiveFS Client<br/>Kernel Module + Hi-Command"]
        HC["HoneyComb Gateway<br/>File / Block / Object<br/>Planned"]
    end
    L <--> NATIVE
    VM <--> NATIVE
    W <--> HC
    APP <--> HC
    OBJ <--> HC
    NATIVE <--> HIVE
    HC <--> HIVE
    subgraph HIVE["THE HIVE"]
        direction LR
        S1["Storage Node"] <--> S2["Storage Node"]
        S2 <--> S3["Storage Node"]
        S3 <--> S4["Additional Nodes"]
    end
    GUI["Centralized Management GUI"] -.-> HIVE
    AI["AI-Assisted Monitoring<br/>and Self-Healing<br/>Development Goal"] -.-> HIVE
    style HIVE fill:#eab308,color:#000,stroke:#a16207
    style HC fill:#fef3c7,color:#000,stroke:#ca8a04
    style GUI fill:#2563eb,color:#fff
    style AI fill:#7c3aed,color:#fff
```

Solid lines represent storage access and communication. Dotted lines represent management and monitoring. The diagram includes planned capabilities.

## A Look Inside HiveFS

These screenshots show earlier versions of the graphical management interface, which continues to evolve.

### Cluster Dashboard

![Cluster Dashboard](assets/Screenshot_20260123_192842.png)

Monitor overall cluster health, capacity and performance.

### Global Filesystem Management

![Global Filesystem Layout](assets/Screenshot_20260123_193037.png)

Manage private filesystems, shared storage and the global directory structure.

### File Versioning and Tagging

![File Versioning and Tags](assets/Screenshot_20260123_193444.png)

Explore historical versions and identify important file versions.

### Storage Node Management

![Storage Node Health](assets/Screenshot_20260123_193614.png)

Monitor individual storage nodes, capacity and system health.

## Current Development Status

| Component | Status |
|---|---|
| Distributed storage architecture | 🟡 Under development |
| Linux kernel filesystem | 🟡 Under development |
| Hi-Command client manager | 🟡 Under development |
| Hive Guard storage manager | 🟡 Under development |
| SSD-oriented KV storage | 🟡 Under development |
| Global namespace | 🟡 Under development |
| Content-addressed storage | 🟡 Integration in progress |
| Metadata and persistent identity | 🟡 Integration in progress |
| Client caching and writeback | 🟡 Integration in progress |
| Erasure coding | 🟡 Under development |
| File versioning | 🟡 Integration in progress |
| File tagging | ⚪ Status to be confirmed |
| Management GUI | 🟡 Under development |
| AI-assisted self-healing | 🔵 Development goal |
| HoneyComb gateway | 🔵 Planned |
| Expanded virtualization support | 🔵 Development goal |
| Native Windows driver | 🔵 Planned |
| Production readiness | 🔴 Not production-ready |

HiveFS is not currently recommended for production workloads or the storage of irreplaceable data. Reliability, recovery, performance and large-scale testing remain important development priorities.

## The Philosophy Behind HiveFS

Storage should not be complicated simply because it has always been complicated. HiveFS is built around the belief that storage systems should manage much of their own infrastructure while remaining transparent and controllable by the people responsible for them.

**Less infrastructure to manage.**  
**Less manual intervention.**  
**More flexibility.**  
**Better use of modern hardware.**

That is HiveFS.
