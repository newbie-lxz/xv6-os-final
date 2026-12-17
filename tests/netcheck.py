#!/usr/bin/env python3
"""Local L2 peer for QEMU Tulip. UDP transport is confined to loopback."""
import os, struct, subprocess, selectors, socket, time, sys
from pathlib import Path

host = bytes.fromhex("52550a000202")
guest = bytes.fromhex("525400123456")
src = bytes([10,0,2,2])
dst = bytes([10,0,2,15])
loop = "127.0.0.1"

def require(ok, what):
    if not ok:
        raise RuntimeError(what)

def check(data):
    if len(data)%2:
        data+=b"\0"
    s=sum(struct.unpack("!%dH"%(len(data)//2),data))
    while s>>16:
        s=(s&65535)+(s>>16)
    return 65535-s

def arp():
    return (b"\xff"*6+host+b"\x08\x06"+struct.pack("!HHBBH",1,2048,6,4,1)
            +host+src+bytes(6)+dst).ljust(60,b"\0")

def packet(port,payload,ip1=src,ip2=dst,mac1=host,mac2=guest,reverse=False):
    n=len(payload)+8
    sp,dp=(port,port+1000) if reverse else (port+1000,port)
    u=struct.pack("!HHHH",sp,dp,n,0)+payload
    pseudo=ip1+ip2+struct.pack("!HH",17,n)
    u=u[:6]+struct.pack("!H",check(pseudo+u) or 65535)+payload
    ip=struct.pack("!BBHHHBBH",69,0,20+n,0,0,64,17,0)+ip1+ip2
    ip=ip[:10]+struct.pack("!H",check(ip))+ip[12:]
    return (mac2+mac1+b"\x08\x00"+ip+u).ljust(60,b"\0")

def verify(frame,port,data):
    require(len(frame)>=42 and frame[:14]==host+guest+b"\x08\x00","Ethernet")
    ip=frame[14:]
    require(ip[0]==69 and ip[9]==17 and ip[12:20]==dst+src and check(ip[:20])==0,"IPv4")
    size=struct.unpack("!H",ip[2:4])[0]
    require(size==28+len(data) and size<=len(ip),"IP size")
    u=ip[20:size]
    require(struct.unpack("!HHH",u[:6])==(port,port+1000,len(u)),"UDP ports")
    require(check(dst+src+struct.pack("!HH",17,len(u))+u)==0,"UDP checksum")
    require(u[8:]==data,"UDP payload")

def selftest():
    require(check(bytes.fromhex("0001f203f4f5f6f7"))==0x220d,"checksum vector")
    require(arp()[38:42]==dst,"ARP")
    for i in (0,1,2,3,127,1472):
        data=bytes(j%256 for j in range(i))
        frame=packet(2000,data,dst,src,guest,host,True)
        verify(frame,2000,data)
        bad=bytearray(frame)
        bad[40]^=1
        try: verify(bytes(bad),2000,data)
        except RuntimeError: pass
        else: raise RuntimeError("checksum negative control")
    print("Host codec self-test PASS (no guest started)")

def main():
    os.chdir(Path(__file__).resolve().parents[1])
    out=Path("net-logs")/time.strftime("%Y%m%d-%H%M%S")
    out.mkdir(parents=True)
    print("Network logs:",out.resolve(),flush=True)
    with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as peer:
        peer.bind((loop,0))
        peer.settimeout(12)
        with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as probe:
            probe.bind((loop,0))
            target=probe.getsockname()
        backend="socket,id=labnet,udp=%s:%d,localaddr=%s:%d"%(loop,peer.getsockname()[1],*target)
        dev="tulip,netdev=labnet,bus=pcie.0,addr=1,mac=52:54:00:12:34:56"
        argv=("qemu-system-riscv64 -machine virt -bios none -kernel kernel/kernel "
              "-m 128M -smp 4 -nographic -snapshot -global virtio-mmio.force-legacy=false "
              f"-drive file={os.environ.get('NET_TEST_IMAGE', 'fs.img')},if=none,format=raw,id=x0 "
              "-device virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0").split()
        argv+=["-netdev",backend,"-device",dev,"-object",
               "filter-dump,id=cap,netdev=labnet,file="+str(out/"packets.pcap")]
        with selectors.DefaultSelector() as sel,(out/"console.log").open("wb") as log:
            p=subprocess.Popen(argv,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
            sel.register(p.stdout,selectors.EVENT_READ)
            buf=bytearray()
            def until(marker,seconds=45):
                end=time.monotonic()+seconds
                while marker not in buf:
                    t=end-time.monotonic()
                    require(t>0 and sel.select(t),"timeout waiting for "+repr(marker))
                    b=os.read(p.stdout.fileno(),8192)
                    require(b,"QEMU stopped")
                    log.write(b)
                    log.flush()
                    buf.extend(b)
                    require(b"panic:" not in buf and b"nettest: FAIL" not in buf,"xv6 failure")
            def push(b):
                peer.sendto(b,target)
            def pop():
                frame,addr=peer.recvfrom(2048)
                require(addr==target,"unexpected peer")
                return frame
            try:
                until(b"$ ")
                require(b"tulip: 21143 ready" in buf,"NIC not detected")
                p.stdin.write(b"nettest\n")
                p.stdin.flush()
                until(b"nettest: waiting for UDP")
                time.sleep(.25)
                push(arp())
                a=pop()
                require(a[:14]==host+guest+b"\x08\x06" and a[20:42]==b"\0\2"+guest+dst+host+src,"ARP reply")
                print("Tulip ARP PASS",flush=True)
                push(packet(2020,b"unbound"))
                for i in range(40):
                    first=bytes([65,i,33])
                    second=bytes([66,i,33])
                    push(packet(2001,second))
                    push(packet(2000,first))
                    verify(pop(),2000,first)
                    verify(pop(),2001,second)
                until(b"80 echoes OK")
                print("Tulip IRQ, 80 UDP echoes, both ports PASS",flush=True)
                push(packet(2000,b"xyz123"))
                verify(pop(),2000,b"xyz")
                push(packet(2000,b""))
                verify(pop(),2000,b"")
                until(b"queue ready")
                for i in range(20):
                    push(packet(2000,bytes([i])))
                    time.sleep(.025)
                push(packet(2001,b"!"))
                until(b"queue drained")
                push(packet(2000,b"Z"))
                until(b"nettest: PASS")
                print("UDP FIFO, truncation, zero length, unbind, overflow, cleanup PASS",flush=True)
            except Exception:
                print("Console tail:",buf[-600:].decode(errors="replace"),flush=True)
                raise
            finally:
                if p.poll() is None:
                    p.terminate()
                    try: p.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        p.kill()
                        p.wait()

if __name__=="__main__":
    if sys.argv[1:]==["--selftest"]: selftest()
    else: main()
