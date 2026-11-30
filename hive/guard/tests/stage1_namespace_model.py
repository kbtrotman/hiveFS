"""Independent contract oracle: no production codec, transaction or Raft imports."""
import copy,json
TYPES={'file':1,'directory':2,'symlink':3,'fifo':4,'character':5,'block':6}
def oid(value):return (value['origin_volume_id'],value['inode_id']) if isinstance(value,dict) else tuple(value)
def timestamp(q,prefix):return [q[prefix+'_seconds'],q[prefix+'_nanoseconds']]
def domain(op):return 'fv' if op in ('fs_bootstrap','fs_volume_create') else 'fo' if op in ('fs_create','fs_create_special') else 'fa' if op=='fs_setattr' else 'fn'
class NamespaceModel:
    def __init__(self):self.volumes={};self.inodes={};self.edges={};self.high={};self.volume_high=0;self.anchor=None;self.requests={};self.last_index=0;self.last_term=0
    def touch(self,id,time,parent=False):
        i=self.inodes[id];i['generation']+=1;i['ctime']=time[:]
        if parent:i['mtime']=time[:]
    def inode(self,id,type,q,root=False):
        time=timestamp(q,'created');target=q.get('target_hex','')
        return dict(kind=2,oid=list(id),type=type,content=1 if type==1 else 2 if type==3 else 0,lifecycle=0,mode=q['mode'],uid=q['uid'],gid=q['gid'],generation=1,size=len(target)//2 if type==3 else 0,links=0 if root else 1,subdirs=0,parent=list(id) if root else [q['parent_origin_volume_id'],q['parent_inode_id']] if type==2 else None,atime=time[:],mtime=time[:],ctime=time[:],target=target,device=[q.get('device_major',0),q.get('device_minor',0)])
    def relationship(self,p,name,c,gen=1):return dict(kind=3,parent=list(p),child=list(c),name=name,type=self.inodes[c]['type'],generation=gen)
    def lose(self,c,time):
        i=self.inodes[c];i['links']-=1;self.touch(c,time)
        if not i['links']:
            i['lifecycle']=1
            if i['type']==2:i['parent']=None
    def apply(self,q,r):
        op=q['op']
        if op in ('fs_bootstrap','fs_volume_create'):
            self.volume_high+=1;v=self.volume_high;c=(v,11);assert r['volume_id']==v
            self.volumes[v]=dict(kind=1,volume=v,generation=1,root=list(c));self.inodes[c]=self.inode(c,2,q,True)
            if op=='fs_bootstrap':self.anchor=dict(kind=5,cluster=117,generation=1,root=list(c))
            return
        if op in ('fs_create','fs_create_special'):
            p=(q['parent_origin_volume_id'],q['parent_inode_id']);v=p[0];n=self.high.get(v,11)+1;self.high[v]=n;c=(v,n);assert oid(r['oid'])==c
            self.inodes[c]=self.inode(c,TYPES[q['type']],q);self.edges[p,q['name_hex']]=self.relationship(p,q['name_hex'],c);self.touch(p,timestamp(q,'created'),True)
            if q['type']=='directory':self.inodes[p]['subdirs']+=1
            return
        if op=='fs_setattr':
            c=(q['origin_volume_id'],q['inode_id']);before=copy.deepcopy(self.inodes[c]);i=self.inodes[c]
            for bit,name in [(1,'mode'),(2,'uid'),(4,'gid')]:
                if q['mask']&bit:i[name]=q[name]
            for bit,name in [(8,'atime'),(16,'mtime')]:
                if q['mask']&bit:i[name]=timestamp(q,name)
            if (i['uid'],i['gid'])!=(before['uid'],before['gid']):i['mode']&=~0o6000
            changed=i!=before;assert r['changed']==changed
            if changed:self.touch(c,timestamp(q,'changed'))
            assert r['generation']==i['generation'];return
        time=timestamp(q,'changed')
        if op=='fs_link':
            p=(q['parent_origin_volume_id'],q['parent_inode_id']);c=(q['target_origin_volume_id'],q['target_inode_id']);self.edges[p,q['name_hex']]=self.relationship(p,q['name_hex'],c);self.inodes[c]['links']+=1;self.touch(c,time);self.touch(p,time,True)
            assert r['generation']==self.inodes[c]['generation'] and r['destination_parent_generation']==self.inodes[p]['generation'];return
        if op in ('fs_unlink','fs_rmdir'):
            p=(q['parent_origin_volume_id'],q['parent_inode_id']);e=self.edges.pop((p,q['name_hex']));c=tuple(e['child']);self.lose(c,time);self.touch(p,time,True)
            if self.inodes[c]['type']==2:self.inodes[p]['subdirs']-=1
            assert r['generation']==self.inodes[c]['generation'] and r['source_parent_generation']==self.inodes[p]['generation'];assert r['lifecycle']==('retained-unlinked' if self.inodes[c]['lifecycle'] else 'active');return
        assert op in ('fs_rename','fs_rename_replace')
        sp=(q['source_parent_origin_volume_id'],q['source_parent_inode_id']);dp=(q['destination_parent_origin_volume_id'],q['destination_parent_inode_id']);sk=(sp,q['source_name_hex']);dk=(dp,q['destination_name_hex']);source=self.edges[sk];c=tuple(source['child']);victim=self.edges.get(dk)
        if sk==dk or victim and tuple(victim['child'])==c:assert not r['changed'];return
        assert r['changed'];directory=self.inodes[c]['type']==2
        if victim:
            v=tuple(victim['child']);self.lose(v,time)
            if directory:self.inodes[dp]['subdirs']-=1
            assert oid(r['replaced_oid'])==v and r['replaced_generation']==self.inodes[v]['generation']
            assert r['replaced_lifecycle']==('retained-unlinked' if self.inodes[v]['lifecycle'] else 'active')
        self.edges.pop(sk);self.edges[dk]=self.relationship(dp,q['destination_name_hex'],c,source['generation']+1);self.touch(c,time)
        if directory and sp!=dp:self.inodes[sp]['subdirs']-=1;self.inodes[dp]['subdirs']+=1;self.inodes[c]['parent']=list(dp)
        self.touch(sp,time,True)
        if sp!=dp:self.touch(dp,time,True)
        assert r['generation']==self.inodes[c]['generation'] and r['source_parent_generation']==self.inodes[sp]['generation'] and r['destination_parent_generation']==self.inodes[dp]['generation'] and r['relationship_generation']==self.edges[dk]['generation']
    def record(self,q,r,term,expected=0):
        assert (r['status'],r.get('outcome'))==(0,expected),(q,r,expected)
        self.last_index=max(self.last_index,r['index']);self.last_term=term
        key=(domain(q['op']),q['request_id']);prior=self.requests.get(key)
        if prior:
            oldq,oldr=prior
            if q!=oldq:assert r['outcome']==6;return
            assert r['replayed'] and r['original_index']==oldr['original_index']
            for field in oldr:
                if field not in ('index','replayed'):assert r[field]==oldr[field],(field,r,oldr)
            return
        if not expected:self.apply(q,r)
        self.requests[key]=(copy.deepcopy(q),copy.deepcopy(r))
    def entries(self,p):return sorted((e for (parent,_),e in self.edges.items() if parent==p),key=lambda e:bytes.fromhex(e['name']))
    def records(self):
        # Recompute count/parent invariants independently from edge topology.
        for id,i in self.inodes.items():
            incoming=[e for e in self.edges.values() if tuple(e['child'])==id];children=self.entries(id)
            assert i['links']==len(incoming);assert i['subdirs']==sum(e['type']==2 for e in children)
            if i['lifecycle']:assert not incoming and not children
            elif i['type']==2:assert i['parent']==list(id) if id[1]==11 else len(incoming)==1 and i['parent']==incoming[0]['parent']
            else:assert incoming
        edges=list(self.edges.values());aliases=[dict(e,kind=4) for e in edges]
        return list(self.volumes.values())+list(self.inodes.values())+edges+aliases+([self.anchor] if self.anchor else [])
    def counters(self):return [dict(kind=1,cluster=117,origin=0,minimum=1,maximum=2**64-1,last=self.volume_high)]+[dict(kind=2,cluster=117,origin=v,minimum=12,maximum=2**64-1,last=n) for v,n in self.high.items()]
def canonical(rows):return sorted(rows,key=lambda row:json.dumps(row,sort_keys=True,separators=(',',':')))
