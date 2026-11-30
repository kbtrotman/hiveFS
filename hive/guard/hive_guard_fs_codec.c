#include "hive_guard_fs_codec.h"
#include <errno.h>
#include <limits.h>
#include <string.h>

_Static_assert(CHAR_BIT == 8 && sizeof(uint64_t) == 8 && sizeof(uint32_t) == 4 &&
               sizeof(uint16_t) == 2 && sizeof(int64_t) == 8, "fixed-width codec integers");
static const uint8_t key_magic[5] = {0, 'H', 'G', 'F', 'S'};
struct reader { const uint8_t *p; size_t left; };
#define TRY(expr) do { int status_ = (expr); if (status_) return status_; } while (0)

static void put(uint8_t **p, uint64_t value, unsigned width)
{
    for (unsigned i = width; i; --i) *(*p)++ = (uint8_t)(value >> ((i - 1) * 8));
}
static int get(struct reader *r, unsigned width, uint64_t *out)
{
    if (r->left < width) return -EMSGSIZE;
    uint64_t value = 0;
    for (unsigned i = 0; i < width; ++i) value = (value << 8) | *r->p++;
    r->left -= width;
    /* Native scalar assignment via memcpy also permits deliberately packed test
     * layouts; input bytes were already decoded explicitly above. */
    memcpy(out, &value, sizeof(value)); return 0;
}
static bool kind_valid(enum hg_fs_kind kind)
{ return kind >= HG_FS_VOLUME && kind <= HG_FS_ANCHOR; }
bool hg_fs_oid_valid(struct hg_fs_oid id)
{ return id.origin_volume_id && id.inode_id >= HG_FS_ROOT_INODE; }
bool hg_fs_oid_equal(struct hg_fs_oid a, struct hg_fs_oid b)
{ return a.origin_volume_id == b.origin_volume_id && a.inode_id == b.inode_id; }
static bool zero_oid(struct hg_fs_oid id)
{ return !id.origin_volume_id && !id.inode_id; }
static void put_oid(uint8_t **p, struct hg_fs_oid id)
{ put(p, id.origin_volume_id, 8); put(p, id.inode_id, 8); }
static int get_oid(struct reader *r, struct hg_fs_oid *id)
{
    TRY(get(r, 8, &id->origin_volume_id)); TRY(get(r, 8, &id->inode_id));
    return hg_fs_oid_valid(*id) ? 0 : -EBADMSG;
}
int hg_fs_oid_encode(struct hg_fs_oid id, void *out, size_t capacity)
{
    if (!out || !hg_fs_oid_valid(id)) return -EINVAL;
    if (capacity < HG_FS_OID_BYTES) return -ENOSPC;
    uint8_t *p = out; put_oid(&p, id); return 0;
}
int hg_fs_oid_decode(const void *bytes, size_t length, struct hg_fs_oid *out)
{
    if (!bytes || !out) return -EINVAL;
    if (length < HG_FS_OID_BYTES) return -EMSGSIZE;
    if (length != HG_FS_OID_BYTES) return -EBADMSG;
    struct reader r = {bytes, length}; struct hg_fs_oid id;
    TRY(get_oid(&r, &id)); *out = id; return 0;
}
int hg_fs_name_validate(const struct hg_fs_name *n)
{
    if (!n || !n->length || n->length > HG_FS_NAME_MAX ||
        memchr(n->bytes, 0, n->length) || memchr(n->bytes, '/', n->length) ||
        (n->bytes[0] == '.' && (n->length == 1 ||
         (n->length == 2 && n->bytes[1] == '.')))) return -EINVAL;
    return 0;
}
int hg_fs_key_validate(const struct hg_fs_key *k)
{
    if (!k) return -EINVAL;
    switch (k->kind) {
    case HG_FS_VOLUME: return k->u.volume_id ? 0 : -EINVAL;
    case HG_FS_ANCHOR: return k->u.cluster_id ? 0 : -EINVAL;
    case HG_FS_INODE: return hg_fs_oid_valid(k->u.inode) ? 0 : -EINVAL;
    case HG_FS_DENTRY:
        if (!hg_fs_oid_valid(k->u.dentry.parent)) return -EINVAL;
        return hg_fs_name_validate(&k->u.dentry.name);
    case HG_FS_ALIAS:
        if (!hg_fs_oid_valid(k->u.alias.parent) || !hg_fs_oid_valid(k->u.alias.child)) return -EINVAL;
        return hg_fs_name_validate(&k->u.alias.name);
    default: return -EOPNOTSUPP;
    }
}
static void key_header(uint8_t **p, enum hg_fs_kind kind)
{
    memcpy(*p, key_magic, sizeof(key_magic)); *p += sizeof(key_magic);
    put(p, HG_FS_SCHEMA, 1); put(p, kind, 1);
}
static size_t key_size(const struct hg_fs_key *k)
{
    switch (k->kind) {
    case HG_FS_VOLUME: case HG_FS_ANCHOR: return HG_FS_KEY_HEADER + 8;
    case HG_FS_INODE: return HG_FS_KEY_HEADER + HG_FS_OID_BYTES;
    case HG_FS_DENTRY: return HG_FS_KEY_HEADER + HG_FS_OID_BYTES + k->u.dentry.name.length + 1;
    case HG_FS_ALIAS: return HG_FS_KEY_HEADER + 2 * HG_FS_OID_BYTES + k->u.alias.name.length + 1;
    default: return 0;
    }
}
int hg_fs_key_encode(const struct hg_fs_key *k, void *out, size_t capacity, size_t *written)
{
    if (!out || !written) return -EINVAL;
    TRY(hg_fs_key_validate(k)); size_t length = key_size(k);
    if (capacity < length) return -ENOSPC;
    uint8_t bytes[HG_FS_MAX_KEY], *p = bytes; key_header(&p, k->kind);
    const struct hg_fs_name *name = NULL;
    switch (k->kind) {
    case HG_FS_VOLUME: put(&p, k->u.volume_id, 8); break;
    case HG_FS_ANCHOR: put(&p, k->u.cluster_id, 8); break;
    case HG_FS_INODE: put_oid(&p, k->u.inode); break;
    case HG_FS_DENTRY: put_oid(&p, k->u.dentry.parent); name = &k->u.dentry.name; break;
    case HG_FS_ALIAS:
        put_oid(&p, k->u.alias.child); put_oid(&p, k->u.alias.parent); name = &k->u.alias.name; break;
    default: return -EOPNOTSUPP;
    }
    if (name) { memcpy(p, name->bytes, name->length); p += name->length; *p++ = 0; }
    if ((size_t)(p - bytes) != length) return -EFAULT;
    memcpy(out, bytes, length); *written = length; return 0;
}
static int key_name(struct reader *r, struct hg_fs_name *out)
{
    if (!r->left) return -EMSGSIZE;
    if (r->left > HG_FS_NAME_MAX + 1) return -E2BIG;
    if (r->p[r->left - 1]) return -EBADMSG;
    out->length = (uint16_t)(r->left - 1);
    memcpy(out->bytes, r->p, out->length); r->p += r->left; r->left = 0;
    return hg_fs_name_validate(out) ? -EBADMSG : 0;
}
int hg_fs_key_decode(const void *bytes, size_t length, struct hg_fs_key *out)
{
    if (!bytes || !out) return -EINVAL;
    if (length < HG_FS_KEY_HEADER) return -EMSGSIZE;
    if (length > HG_FS_MAX_KEY) return -E2BIG;
    const uint8_t *p = bytes;
    if (memcmp(p, key_magic, sizeof(key_magic)) || p[5] != HG_FS_SCHEMA) return -EPROTONOSUPPORT;
    struct hg_fs_key k = {0}; k.kind = p[6];
    struct reader r = {p + HG_FS_KEY_HEADER, length - HG_FS_KEY_HEADER};
    switch (k.kind) {
    case HG_FS_VOLUME: TRY(get(&r, 8, &k.u.volume_id)); break;
    case HG_FS_ANCHOR: TRY(get(&r, 8, &k.u.cluster_id)); break;
    case HG_FS_INODE: TRY(get_oid(&r, &k.u.inode)); break;
    case HG_FS_DENTRY: TRY(get_oid(&r, &k.u.dentry.parent)); TRY(key_name(&r, &k.u.dentry.name)); break;
    case HG_FS_ALIAS:
        TRY(get_oid(&r, &k.u.alias.child)); TRY(get_oid(&r, &k.u.alias.parent));
        TRY(key_name(&r, &k.u.alias.name)); break;
    default: return -EOPNOTSUPP;
    }
    if (r.left || hg_fs_key_validate(&k)) return -EBADMSG;
    *out = k; return 0;
}
int hg_fs_prefix_encode(enum hg_fs_kind kind, struct hg_fs_oid id, void *out,
                        size_t capacity, size_t *written)
{
    if (!out || !written || !hg_fs_oid_valid(id) || (kind != HG_FS_DENTRY && kind != HG_FS_ALIAS)) return -EINVAL;
    if (capacity < HG_FS_PARENT_PREFIX) return -ENOSPC;
    uint8_t bytes[HG_FS_PARENT_PREFIX], *p = bytes; key_header(&p, kind); put_oid(&p, id);
    memcpy(out, bytes, sizeof(bytes)); *written = sizeof(bytes); return 0;
}
bool hg_fs_type_valid(uint8_t type)
{ return type>=HG_FS_REGULAR && type<=HG_FS_BLOCK; }
int hg_fs_target_validate(const uint8_t *target,size_t length)
{return target && length && length<=HG_FS_TARGET_MAX && !memchr(target,0,length)?0:-EINVAL;}
static bool time_valid(struct hg_fs_time t)
{ return t.nanoseconds < 1000000000u; }
int hg_fs_record_validate(const struct hg_fs_record *r)
{
    if (!r) return -EINVAL;
    switch (r->kind) {
    case HG_FS_VOLUME: {
        const struct hg_fs_volume *v = &r->u.volume;
        return v->volume_id && v->generation && v->root.origin_volume_id == v->volume_id &&
               v->root.inode_id == HG_FS_ROOT_INODE ? 0 : -EINVAL;
    }
    case HG_FS_ANCHOR:
        return r->u.anchor.cluster_id && r->u.anchor.generation && hg_fs_oid_valid(r->u.anchor.root) &&
               r->u.anchor.root.inode_id == HG_FS_ROOT_INODE ? 0 : -EINVAL;
    case HG_FS_INODE: {
        const struct hg_fs_inode *i = &r->u.inode;
        if (!hg_fs_type_valid(i->type)) return -EOPNOTSUPP;
        if(i->lifecycle>HG_FS_RETAINED || (i->lifecycle==HG_FS_RETAINED &&
           (i->ordinary_links || i->oid.inode_id==HG_FS_ROOT_INODE)))return -EINVAL;
        if (!hg_fs_oid_valid(i->oid) || !i->generation || (i->mode & ~07777u) ||
            !time_valid(i->atime) || !time_valid(i->mtime) || !time_valid(i->ctime)) return -EINVAL;
        if(i->type!=HG_FS_SYMLINK && i->target_length)return -EINVAL;
        if(i->type!=HG_FS_CHARACTER && i->type!=HG_FS_BLOCK && (i->device_major || i->device_minor))return -EINVAL;
        if(i->type>=HG_FS_SYMLINK) {
            if(i->has_parent || !zero_oid(i->parent) || i->subdirectories || i->oid.inode_id==HG_FS_ROOT_INODE)return -EINVAL;
            if(i->type==HG_FS_SYMLINK)return i->mode==0777 && i->content==HG_FS_CONTENT_INLINE_TARGET &&
                i->size==i->target_length && !hg_fs_target_validate(i->target,i->target_length)?0:-EINVAL;
            return i->size==0 && i->content==HG_FS_CONTENT_NONE?0:-EINVAL;
        }
        if (i->size) return -EOPNOTSUPP; /* Ordinary content remains unsupported. */
        if (i->type == HG_FS_REGULAR)
            return i->oid.inode_id != HG_FS_ROOT_INODE && i->content == HG_FS_CONTENT_EMPTY &&
                   !i->has_parent && zero_oid(i->parent) && !i->subdirectories ? 0 : -EINVAL;
        if(i->type==HG_FS_DIRECTORY && i->lifecycle==HG_FS_RETAINED)
            return i->content==HG_FS_CONTENT_NONE && !i->has_parent && zero_oid(i->parent) && !i->subdirectories?0:-EINVAL;
        if (i->content != HG_FS_CONTENT_NONE || !i->has_parent || !hg_fs_oid_valid(i->parent)) return -EINVAL;
        bool root = i->oid.inode_id == HG_FS_ROOT_INODE;
        return root ? (hg_fs_oid_equal(i->oid, i->parent) && !i->ordinary_links ? 0 : -EINVAL) :
                      (!hg_fs_oid_equal(i->oid, i->parent) && i->ordinary_links == 1 ? 0 : -EINVAL);
    }
    case HG_FS_DENTRY: case HG_FS_ALIAS: {
        const struct hg_fs_entry *e = &r->u.entry;
        if (!hg_fs_type_valid(e->child_type)) return -EOPNOTSUPP;
        if (!hg_fs_oid_valid(e->parent) || !hg_fs_oid_valid(e->child) || !e->generation ||
            hg_fs_oid_equal(e->parent, e->child) ||
            (e->child.inode_id == HG_FS_ROOT_INODE && e->child_type != HG_FS_DIRECTORY)) return -EINVAL;
        return hg_fs_name_validate(&e->name);
    }
    default: return -EOPNOTSUPP;
    }
}
static void record_key(const struct hg_fs_record *r, struct hg_fs_key *k)
{
    memset(k, 0, sizeof(*k)); k->kind = r->kind;
    switch (r->kind) {
    case HG_FS_VOLUME: k->u.volume_id = r->u.volume.volume_id; break;
    case HG_FS_INODE: k->u.inode = r->u.inode.oid; break;
    case HG_FS_DENTRY: k->u.dentry.parent = r->u.entry.parent; k->u.dentry.name = r->u.entry.name; break;
    case HG_FS_ALIAS:
        k->u.alias.child = r->u.entry.child; k->u.alias.parent = r->u.entry.parent;
        k->u.alias.name = r->u.entry.name; break;
    case HG_FS_ANCHOR: k->u.cluster_id = r->u.anchor.cluster_id; break;
    }
}
static size_t payload_size(const struct hg_fs_record *r)
{
    switch (r->kind) {
    case HG_FS_VOLUME: case HG_FS_ANCHOR: return 32;
    case HG_FS_INODE: return 100 + (r->u.inode.lifecycle==HG_FS_RETAINED?1:0) + (r->u.inode.has_parent ? HG_FS_OID_BYTES : 0) +
        (r->u.inode.type==HG_FS_SYMLINK?2+r->u.inode.target_length:
         (r->u.inode.type==HG_FS_CHARACTER || r->u.inode.type==HG_FS_BLOCK)?8:0);
    case HG_FS_DENTRY: case HG_FS_ALIAS: return 46 + r->u.entry.name.length;
    default: return 0;
    }
}
static void put_time(uint8_t **p, struct hg_fs_time t)
{ put(p, (uint64_t)t.seconds, 8); put(p, t.nanoseconds, 4); }
static int get_time(struct reader *r, struct hg_fs_time *t)
{
    uint64_t seconds, ns; TRY(get(r, 8, &seconds)); TRY(get(r, 4, &ns));
    t->seconds = seconds <= INT64_MAX ? (int64_t)seconds : -1 - (int64_t)(UINT64_MAX - seconds);
    t->nanoseconds = (uint32_t)ns; return 0;
}
int hg_fs_record_encode(const struct hg_fs_record *r, void *key, size_t key_capacity,
                        size_t *key_length, void *value, size_t value_capacity, size_t *value_length)
{
    if (!key || !value || !key_length || !value_length) return -EINVAL;
    TRY(hg_fs_record_validate(r));
    struct hg_fs_key k; record_key(r, &k);
    size_t n = payload_size(r), kn;
    if (value_capacity < HG_FS_VALUE_HEADER + n || key_capacity < key_size(&k)) return -ENOSPC;
    uint8_t kb[HG_FS_MAX_KEY], vb[HG_FS_MAX_VALUE], *p = vb;
    TRY(hg_fs_key_encode(&k, kb, sizeof(kb), &kn));
    memcpy(p, "HGFR", 4); p += 4; put(&p, r->kind==HG_FS_INODE && r->u.inode.lifecycle==HG_FS_RETAINED?2:HG_FS_SCHEMA, 2); put(&p, r->kind, 1);
    put(&p, 0, 1); put(&p, 0, 4); put(&p, n, 4);
    switch (r->kind) {
    case HG_FS_VOLUME:
        put(&p, r->u.volume.volume_id, 8); put_oid(&p, r->u.volume.root); put(&p, r->u.volume.generation, 8); break;
    case HG_FS_ANCHOR:
        put(&p, r->u.anchor.cluster_id, 8); put_oid(&p, r->u.anchor.root); put(&p, r->u.anchor.generation, 8); break;
    case HG_FS_INODE: {
        const struct hg_fs_inode *i = &r->u.inode;
        put_oid(&p, i->oid); put(&p, i->type, 1); put(&p, i->content, 1);
        put(&p, i->has_parent, 1); put(&p, 0, 1);
        put(&p, i->mode, 4); put(&p, i->uid, 4); put(&p, i->gid, 4);
        put(&p, i->generation, 8); put(&p, i->size, 8); put(&p, i->ordinary_links, 8); put(&p, i->subdirectories, 8);
        put_time(&p, i->atime); put_time(&p, i->mtime); put_time(&p, i->ctime);
        if (i->has_parent) put_oid(&p, i->parent);
        if(i->type==HG_FS_SYMLINK){put(&p,i->target_length,2);memcpy(p,i->target,i->target_length);p+=i->target_length;}
        if(i->type==HG_FS_CHARACTER || i->type==HG_FS_BLOCK){put(&p,i->device_major,4);put(&p,i->device_minor,4);}
        if(i->lifecycle==HG_FS_RETAINED)put(&p,i->lifecycle,1);
        break;
    }
    case HG_FS_DENTRY: case HG_FS_ALIAS: {
        const struct hg_fs_entry *e = &r->u.entry;
        put_oid(&p, e->parent); put_oid(&p, e->child); put(&p, e->child_type, 1); put(&p, 0, 3);
        put(&p, e->generation, 8); put(&p, e->name.length, 2);
        memcpy(p, e->name.bytes, e->name.length); p += e->name.length; break;
    }
    }
    if ((size_t)(p - vb) != HG_FS_VALUE_HEADER + n) return -EFAULT;
    memcpy(key, kb, kn); memcpy(value, vb, HG_FS_VALUE_HEADER + n);
    *key_length = kn; *value_length = HG_FS_VALUE_HEADER + n; return 0;
}
static int get_payload(struct reader *r, struct hg_fs_record *record)
{
    uint64_t x;
    switch (record->kind) {
    case HG_FS_VOLUME:
        TRY(get(r, 8, &record->u.volume.volume_id)); TRY(get_oid(r, &record->u.volume.root));
        return get(r, 8, &record->u.volume.generation);
    case HG_FS_ANCHOR:
        TRY(get(r, 8, &record->u.anchor.cluster_id)); TRY(get_oid(r, &record->u.anchor.root));
        return get(r, 8, &record->u.anchor.generation);
    case HG_FS_INODE: {
        struct hg_fs_inode *i = &record->u.inode;
        TRY(get_oid(r, &i->oid)); TRY(get(r, 1, &x)); i->type = (uint8_t)x;
        TRY(get(r, 1, &x)); i->content = (uint8_t)x;
        TRY(get(r, 1, &x)); if (x > 1) return -EBADMSG; i->has_parent = x != 0;
        TRY(get(r, 1, &x)); if (x) return -EBADMSG;
        TRY(get(r, 4, &x)); i->mode = (uint32_t)x;
        TRY(get(r, 4, &x)); i->uid = (uint32_t)x;
        TRY(get(r, 4, &x)); i->gid = (uint32_t)x;
        TRY(get(r, 8, &i->generation)); TRY(get(r, 8, &i->size));
        TRY(get(r, 8, &i->ordinary_links)); TRY(get(r, 8, &i->subdirectories));
        TRY(get_time(r, &i->atime)); TRY(get_time(r, &i->mtime)); TRY(get_time(r, &i->ctime));
        if (i->has_parent) TRY(get_oid(r, &i->parent));
        if(i->type==HG_FS_SYMLINK) {
            TRY(get(r,2,&x));if(!x || x>HG_FS_TARGET_MAX)return -EBADMSG;
            if(x>r->left)return -EMSGSIZE;
            i->target_length=x;memcpy(i->target,r->p,x);r->p+=x;r->left-=x;
        }
        if(i->type==HG_FS_CHARACTER || i->type==HG_FS_BLOCK){TRY(get(r,4,&x));i->device_major=x;TRY(get(r,4,&x));i->device_minor=x;}
        return 0;
    }
    case HG_FS_DENTRY: case HG_FS_ALIAS: {
        struct hg_fs_entry *e = &record->u.entry;
        TRY(get_oid(r, &e->parent)); TRY(get_oid(r, &e->child));
        TRY(get(r, 1, &x)); e->child_type = (uint8_t)x;
        TRY(get(r, 3, &x)); if (x) return -EBADMSG;
        TRY(get(r, 8, &e->generation)); TRY(get(r, 2, &x));
        if (x > HG_FS_NAME_MAX) return -E2BIG;
        if (x > r->left) return -EMSGSIZE;
        e->name.length = (uint16_t)x; memcpy(e->name.bytes, r->p, e->name.length);
        r->p += e->name.length; r->left -= e->name.length; return 0;
    }
    default: return -EOPNOTSUPP;
    }
}
int hg_fs_record_decode(const void *key, size_t key_length, const void *value,
                        size_t value_length, struct hg_fs_record *out)
{
    if (!key || !value || !out) return -EINVAL;
    struct hg_fs_key k; TRY(hg_fs_key_decode(key, key_length, &k));
    if (value_length < HG_FS_VALUE_HEADER) return -EMSGSIZE;
    if (value_length > HG_FS_MAX_VALUE) return -E2BIG;
    const uint8_t *v = value;
    if (memcmp(v, "HGFR", 4)) return -EPROTONOSUPPORT;
    struct reader h = {v + 4, 12}; uint64_t version, kind, reserved, flags, n;
    TRY(get(&h, 2, &version)); TRY(get(&h, 1, &kind)); TRY(get(&h, 1, &reserved));
    TRY(get(&h, 4, &flags)); TRY(get(&h, 4, &n));
    if (version != HG_FS_SCHEMA && !(version==2 && kind==HG_FS_INODE)) return -EPROTONOSUPPORT;
    if (!kind_valid((enum hg_fs_kind)kind)) return -EOPNOTSUPP;
    if (reserved || flags || kind != (uint64_t)k.kind) return -EBADMSG;
    if (n > HG_FS_MAX_VALUE - HG_FS_VALUE_HEADER) return -E2BIG;
    if (n > value_length - HG_FS_VALUE_HEADER) return -EMSGSIZE;
    if (n != value_length - HG_FS_VALUE_HEADER) return -EBADMSG;
    struct hg_fs_record record = {0}; record.kind = (enum hg_fs_kind)kind;
    struct reader r = {v + HG_FS_VALUE_HEADER, (size_t)n}; TRY(get_payload(&r, &record));
    if(version==2){uint64_t state;TRY(get(&r,1,&state));if(state!=HG_FS_RETAINED)return -EBADMSG;record.u.inode.lifecycle=state;}
    if (r.left) return -EBADMSG;
    int rc = hg_fs_record_validate(&record);
    if (rc) return rc == -EINVAL ? -EBADMSG : rc;
    struct hg_fs_key expected; record_key(&record, &expected);
    uint8_t kb[HG_FS_MAX_KEY]; size_t kn; TRY(hg_fs_key_encode(&expected, kb, sizeof(kb), &kn));
    if (kn != key_length || memcmp(kb, key, kn)) return -EBADMSG;
    *out = record; return 0;
}
