#!/usr/bin/env python3
"""Actual ESPHome native API over TCP, dummy RTU PTY. No HA/device access."""
import asyncio
import json
import os
from pathlib import Path
import pty
import re
from types import SimpleNamespace
import yaml
from jinja2 import Environment
import select
import subprocess
import sys
import tempfile
import time

from aioesphomeapi import APIClient

LINK=Path("/tmp/ems-m1e-rtu")
KEY="AQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQE="


def frame(data):
    crc=0xFFFF
    for byte in data:
        crc^=byte
        for _ in range(8):
            crc=(crc>>1) ^ (0xA001 if crc&1 else 0)
    return bytes(data)+crc.to_bytes(2,"little")


def expect(fd,pdu,timeout=3):
    wanted=frame(pdu)
    out=bytearray()
    end=time.monotonic()+timeout
    while len(out)<len(wanted):
        left=end-time.monotonic()
        assert left>0 and select.select([fd],[],[],left)[0], out.hex()
        out.extend(os.read(fd,len(wanted)-len(out)))
    assert bytes(out)==wanted, (out.hex(),wanted.hex())


def quiet(fd,seconds=.15):
    assert not select.select([fd],[],[],seconds)[0], "unexpected dummy RTU frame"


def ha_packet(captured=None,token='a'*32):
    # Render the actual shipped HA attribute template with fixture states.
    # HA's Jinja helpers are mimicked only for this isolated native-API test.
    config=yaml.safe_load(Path(__file__).with_name("home_assistant_p2_observation.yaml").read_text())
    template=config["template"][0]["sensor"][0]["attributes"]["packet"]
    roles=re.findall(r"\('([^']+)', '([^']+)'\)",template)
    assert len(roles)==27, roles
    now=int(time.time())-1 if captured is None else captured
    reported=min(now,int(time.time()))
    states={}
    for role,entity in roles:
        if entity.startswith("binary_sensor."):
            value,unit="on",""
        elif role.endswith("_current") or role.startswith("p1_"):
            value,unit="0.125","A"
        elif "_temp_" in role:
            value,unit="18.2","°C"
        elif "_cell_" in role:
            value,unit="3.335","V"
        elif role.endswith("_age"):
            value,unit="0.2","s"
        else:
            value,unit="0",""
        states[entity]=SimpleNamespace(state=value,last_reported=reported,
                                       attributes={"unit_of_measurement":unit})
    env=Environment()
    env.filters["to_json"]=lambda v:json.dumps(v,ensure_ascii=False,separators=(",",":"))
    env.globals.update(as_timestamp=lambda t,default=0:t,now=lambda:now,
                       states=states,trigger=SimpleNamespace(to_state=SimpleNamespace(state=token)))
    return env.from_string(template).render().strip()


async def scenario(fd,zero=False,expiry=None,handover=None,power500=None,discharge=False):
    physical=bool(expiry and expiry.startswith("physical"))
    slow=expiry=="physical_slow"
    missing_reply=expiry=="physical_timeout"
    explicit=bool(expiry and expiry.startswith("physical_exit"))
    constant=explicit or expiry=="physical_late"
    for attempt in range(20):
        client=APIClient("127.0.0.1",16053,noise_psk=KEY,expected_name="m1e-api-pty")
        try:
            await asyncio.wait_for(client.connect(login=True),3)
            break
        except Exception:
            await client.disconnect()
            if attempt==19:
                raise
            await asyncio.sleep(.2)
    refresh_task=None
    try:
        _,services=await client.list_entities_services()
        names={s.name:s for s in services}
        assert {"ems_remote_status","ems_remote_p2_diagnostics","ems_remote_prepare","ems_remote_submit","ems_remote_revoke"} <= names.keys(), names
        async def call(name,data=None):
            response=await client.execute_service(names["ems_remote_"+name],data or {},return_response=True,timeout=3)
            assert response is not None and response.success, response
            value=json.loads(response.response_data)
            if name=="discharge_status":
                assert len(response.response_data)<=4096 and value["accepted"],value
            if name in ("status", "p2_diagnostics"):
                assert len(response.response_data) <= 4096, (name,len(response.response_data))
                assert value["accepted"],value
                if name=="status":
                    assert "rows" not in value["local_observations"]["p2_observations"],value
                else:
                    assert "p2_arm" not in value and "last_accepted" not in value,value
                    assert set(value["local_observations"])=={"p2_observations"},value
            assert value["live_authorized"] is False and value["physical_effect_verified"] is False, value
            return value
        status=await call("status")
        assert status["backend"]=="DUMMY_PTY" and status["state"]=="NATIVE",status
        assert not status["local_observations"]["remote_mode_seen"], status
        if handover or physical:
            subscriptions=set()
            subscribed=asyncio.Event()
            def on_sub(entity,attribute):
                subscriptions.add((entity,attribute or ""))
                if {("sensor.ems_p2_observation","packet"),("sensor.ems_safety_heartbeat","")} <= subscriptions:
                    subscribed.set()
            client.subscribe_home_assistant_states(on_sub)
            await asyncio.wait_for(subscribed.wait(),3)
            def heartbeat(token):
                client.send_home_assistant_state("sensor.ems_safety_heartbeat","",token)
            def packet(token,captured):
                client.send_home_assistant_state("sensor.ems_p2_observation","packet",
                                                ha_packet(captured=captured,token=token))
            async def source_state(field):
                for _ in range(50):
                    observed=(await call("status"))["local_observations"]["p2_observations"]
                    if observed[field]:
                        return observed
                    await asyncio.sleep(.01)
                raise AssertionError((field,observed))
            heartbeat("a"*32)
            start=int(time.time())-(1 if physical else 4)
            packet("a"*32,start)
            await source_state("snapshot_complete_current")
            if physical:
                async def keep_source_fresh():
                    i=1
                    while True:
                        await asyncio.sleep(5 if slow or missing_reply else 3)
                        token=f"{i:032x}"
                        heartbeat(token)
                        packet(token,int(time.time()))
                        i+=1
                refresh_task=asyncio.create_task(keep_source_fresh())
        if zero and not expiry and not handover:
            # Exercise the actual state attribute subscription and JSON decoder,
            # not a direct C++ Receiver fixture or an actuator API.
            subscribed=asyncio.Event()
            def on_sub(entity,attribute):
                if (entity,attribute)==("sensor.ems_p2_observation","packet"):
                    subscribed.set()
            client.subscribe_home_assistant_states(on_sub)
            await asyncio.wait_for(subscribed.wait(),3)
            packet=ha_packet()
            client.send_home_assistant_state("sensor.ems_p2_observation","packet",packet)
            for _ in range(50):
                observed=(await call("status"))["local_observations"]["p2_observations"]
                if observed["rx_count"]>0:
                    break
                await asyncio.sleep(.04)
            assert observed["received"] and observed["last_reason"]=="ACCEPTED",observed
            assert observed["snapshot_complete_current"],observed
            detailed=(await call("p2_diagnostics"))["local_observations"]["p2_observations"]
            assert detailed["snapshot_complete_current"],detailed
            assert len(detailed["rows"])==27 and detailed["rows"]["pack1_current"]["value"]==.125,detailed
            assert "rows" not in observed,observed
            print("P2 COMPACT STATUS + SEPARATE 27-ROW DIAGNOSTICS PASS")
            # Exercise the same three read-only actions as the EMS page.
            for _ in range(12):
                for name in ("status","p2_diagnostics","discharge_status"):
                    row=await call(name)
                    assert row["boot"]==status["boot"] and "last_accepted" not in row,row
            quiet(fd,.05)
            print("REPEATED STATUS / DIAGNOSTICS / P3 PASS: SAME BOOT, NO RTU WRITES")
            client.send_home_assistant_state("sensor.ems_p2_observation","packet","bad-packet")
            for _ in range(30):
                observed=(await call("status"))["local_observations"]["p2_observations"]
                if observed["last_reason"]=="PREFIX":
                    break
                await asyncio.sleep(.04)
            assert observed["last_reason"]=="PREFIX" and not observed["received"],observed
            # Field reproduction: capture two seconds ahead of receiver UTC.
            future=ha_packet(captured=int(time.time())+2,token="b"*32)
            client.send_home_assistant_state("sensor.ems_p2_observation","packet",future)
            saw_wait=False
            for _ in range(100):
                observed=(await call("status"))["local_observations"]["p2_observations"]
                saw_wait |= observed["waiting_for_clock"]
                if observed["last_reason"]=="ACCEPTED_AFTER_CLOCK_CATCHUP":
                    break
                await asyncio.sleep(.04)
            assert saw_wait and observed["last_reason"]=="ACCEPTED_AFTER_CLOCK_CATCHUP",observed
            assert observed["received"] and observed["accepted_count"]==2,observed
            assert observed["receiver_wall_s"]>=observed["last_capture_s"],observed
            print("P2 HA TEMPLATE + NATIVE ATTRIBUTE RECEIVE AND CLOCK CATCHUP PASS")
        boot=status["boot"]
        scope=dict(owner="9",generation="1",session="41",revisions=["1","2","3","4","5"])
        if discharge:
            s=await call("discharge_status")
            assert s["p3_provider"] and s["synthetic"],s
            ticket=await call("prepare_discharge",scope)
            assert ticket["accepted"],ticket
            payload=dict(scope,boot=boot,challenge=ticket["challenge"],
                         deadline=ticket["deadline"],sequence="1",
                         requested_discharge_mw=ticket["requested_discharge_mw"],
                         target_soc_milli_pct=ticket["target_soc_milli_pct"],
                         started_ms=ticket["p3_started_ms"],
                         stop_by_ms=ticket["p3_stop_by_ms"],finish_by_ms=ticket["p3_finish_by_ms"])
            for bad in (dict(payload,requested_discharge_mw=500001),
                        dict(payload,finish_by_ms=str(int(payload["finish_by_ms"])+1)),
                        dict(payload,sequence="2")):
                assert not (await call("submit_discharge",bad))["accepted"],bad
            quiet(fd)
            assert (await call("submit_discharge",payload))["accepted"]
            def write(reg,value):
                expect(fd,[126,16,reg>>8,reg&255,0,1,2,value>>8,value&255],8)
                os.write(fd,frame([126,16,reg>>8,reg&255,0,1]))
            def read(reg,value):
                expect(fd,[126,3,reg>>8,reg&255,0,1],8)
                os.write(fd,frame([126,3,2,value>>8,value&255]))
            def pair(reg,value):
                write(reg,value)
                read(reg,value)
            pair(1101,10)
            if discharge=="preactivation":
                # Staging evidence is lost before mode-on. Only FC03, no FC16.
                read(1100,0)
            else:
                pair(1104,1)
                read(1105,2)
                read(1110,800)
                pair(1109,0)
                pair(1100,1)
                if discharge!="readlimit":
                    read(1101,10)
                if discharge=="delayed":
                    quiet(fd,.35)  # first zero still lacks fresh P1, no write
                if discharge=="stop":
                    assert (await call("stop_discharge",payload))["accepted"]
                elif discharge!="readlimit":
                    pair(1109,33)
                write(1100,0)
                if discharge=="delayed":
                    read(1100,1)
                    quiet(fd,.5)
                read(1100,0)
            for _ in range(50):
                s=await call("discharge_status")
                if s["p3_native_observed"]:
                    break
                await asyncio.sleep(.05)
            assert s["p3_native_observed"] and s["synthetic"],s
            no_output=discharge in ("stop","preactivation","readlimit")
            assert s["p3_effect_observed"] == (not no_output and discharge!="loss"),s
            assert s["p3_applied_w"]==(0 if no_output else 495),s
            if discharge=="preactivation":
                assert "activation_probe" not in s,s
            else:
                probe=s["activation_probe"]
                assert probe["reg1100_raw"]==1,s
                assert probe["watchdog_read_verified"]==(discharge!="readlimit"),s
            if discharge=="readlimit":
                assert s["p3_stop_reason"]=="P3_PACK_RESERVE" and not s["p3_zero_observed"],s
            if discharge=="readgap":
                assert s["host_handover_retire_count"]==1,s
            if discharge in ("shortread","readgap"):
                assert s["p3_zero_observed"] and s["p3_stop_reason"]=="P3_EFFECT_OBSERVED",s
            assert not (await call("submit_discharge",payload))["accepted"]
            assert not (await call("stop_discharge",payload))["accepted"]
            quiet(fd,.5)
            print("P3 DISCHARGE DUMMY RTU PASS: bounded candidate + verified explicit stop; synthetic only")
            return
        for bad in (dict(scope,owner="09"),dict(scope,owner="18446744073709551616"),
                    dict(scope,revisions=["1"]),dict(scope,generation="2")):
            assert not (await call("prepare",bad))["accepted"]
            assert not (await call("prepare_zero",bad))["accepted"]
        quiet(fd)
        prepare_name="prepare_zero" if zero else "prepare"
        submit_name="submit_zero" if zero else "submit"
        if handover=="normal":
            heartbeat("d"*32) # producer heartbeat ahead before admission
            await source_state("source_handover")
            await source_state("snapshot_complete_current")
        ticket=await call(prepare_name,scope)
        assert ticket["accepted"] and ticket["reason"]=="TICKET_ISSUED",ticket
        assert ticket["boot"]==boot and ticket["state"]=="NATIVE"
        payload=dict(scope,boot=boot,challenge=ticket["challenge"],deadline=ticket["deadline"],
                     sequence="1",requested_grid_mw=1000000,grid_start_budget_mw=800000,
                     requested_solar_charge_mw=300000,charge_current_ma=15000,
                     total_charge_ceiling_ma=20000,target_soc_milli_pct=85000)
        if power500:
            assert not zero and not expiry and not handover
            payload.update(charge_current_ma=10000,total_charge_ceiling_ma=10000,
                           requested_solar_charge_mw=0)
            for bad in (dict(payload,charge_current_ma=10001),
                        dict(payload,total_charge_ceiling_ma=10001)):
                assert not (await call("submit",bad))["accepted"],bad
            quiet(fd)
        wrong_boot="1" if boot!="1" else "2"
        bads=(dict(payload,boot=wrong_boot),dict(payload,deadline="0"),dict(payload,sequence="01"),
              dict(payload,charge_current_ma=20001),dict(payload,total_charge_ceiling_ma=21000),
              dict(payload,owner="8"),dict(payload,challenge=str(int(ticket["challenge"])+1)))
        for bad in bads:
            assert not (await call("submit",bad))["accepted"],bad
        quiet(fd)
        zero_payload={k:v for k,v in payload.items() if k not in (
            "requested_grid_mw","grid_start_budget_mw","requested_solar_charge_mw",
            "charge_current_ma","total_charge_ceiling_ma")}
        if zero:
            assert not (await call("submit",payload))["accepted"]
            assert not (await call("submit_zero",dict(zero_payload,target_soc_milli_pct=0)))["accepted"]
        else:
            assert not (await call("submit_zero",zero_payload))["accepted"]
        quiet(fd)
        ack=await call(submit_name,zero_payload if zero else payload)
        assert ack["accepted"] and ack["reason"]=="QUEUED",ack
        def write(reg,value):
            hi,lo=reg>>8,reg&255
            expect(fd,[126,16,hi,lo,0,1,2,value>>8,value&255])
            os.write(fd,frame([126,16,hi,lo,0,1]))
        def read(reg,value):
            expect(fd,[126,3,reg>>8,reg&255,0,1])
            os.write(fd,frame([126,3,2,value>>8,value&255]))
        def pair(reg,value):
            write(reg,value)
            read(reg,value)
        if missing_reply:
            # Actual first watchdog write is transmitted, but no matching
            # response arrives. This must still fault; no further frame.
            await asyncio.to_thread(expect,fd,[126,16,4,77,0,1,2,0,10],10)
            await asyncio.sleep(3)
            failed=await call("status")
            assert failed["state"]=="FAULT_LOCKED",failed
            quiet(fd,.5)
            print("P2 PHYSICAL NO-REPLY TIMEOUT LOCKED, NO REPLAY OR FURTHER TX")
            return
        if physical:
            # Exact deployed physical mapping, not the old dummy mode-5 path.
            # The provider revokes policy authority as soon as the final
            # activation FC16 ACK transitions to passive. Both raw FC03s must
            # still complete, without any refresh/exit/positive command.
            if slow:
                # Replay the full physical sequence using a real RTU
                # response delay + 600 ms turnaround, while HA renews its
                # actual observation packet at the deployed five-second cadence.
                # This takes longer than the old 12 s ticket. Exact expect()
                # enforces one transmission per operation and activation last.
                start_entry=time.monotonic()
                ops=((True,1101,10),(False,1101,10),(True,1104,1),(False,1104,1),
                     (False,1105,2),(False,1110,850),(True,1109,0),(False,1109,0),
                     (True,1100,1),(False,1100,1),(False,1101,9))
                for i,(writing,reg,value) in enumerate(ops):
                    hi,lo=reg>>8,reg&255
                    request=([126,16,hi,lo,0,1,2,value>>8,value&255] if writing
                             else [126,3,hi,lo,0,1])
                    await asyncio.to_thread(expect,fd,request,10)
                    await asyncio.sleep(1.35)
                    reply=[126,16,hi,lo,0,1] if writing else [126,3,2,value>>8,value&255]
                    os.write(fd,frame(reply))
                    if i==8:
                        elapsed=time.monotonic()-start_entry
                        assert elapsed>12,elapsed
                        print(f"P2 PHYSICAL FIELD TIMING REGRESSION: {elapsed:.2f}s entry, unchanged exact ticket")
            else:
                pair(1101,10)
                pair(1104,1)
                read(1105,2)
                read(1110,850)
                pair(1109,0)
                write(1100,1)
                read(1100,1)
                read(1101,0 if expiry=="physical_bad" else 10 if constant else 9)
            if expiry=="physical_bad":
                for _ in range(50):
                    status=await call("status")
                    if status["state"]=="FAULT_LOCKED":
                        break
                    await asyncio.sleep(.02)
                assert status["state"]=="FAULT_LOCKED",status
                quiet(fd,.25)
                print("P2 PHYSICAL PASSIVE COUNTDOWN MISMATCH LOCKED, NO FURTHER TX")
                return
            for _ in range(50):
                status=await call("status")
                if status.get("activation_probe",{}).get("watchdog_read_verified"):
                    break
                await asyncio.sleep(.02)
            phase="EXIT_OBSERVATION" if explicit else "EXPIRY_OBSERVATION"
            assert status["state"]==phase,status
            assert status["activation_probe"]["reg1100_raw"]==1,status
            assert status["activation_probe"]["reg1101_raw"]==(10 if constant else 9),status
            assert status["last_accepted"]["deadline"]==ticket["deadline"],status
            print("P2 EXACT PHYSICAL ENTRY + READBACK AFTER WRITE AUTHORITY RETIRED PASS")
            if constant:
                # The actual encrypted client sees the same readback/status
                # shapes. Use a constant watchdog WORD across the whole run.
                bound=status["passive_expiry_until_ms"]
                async def mode_poll(mode,timeout=8):
                    await asyncio.to_thread(expect,fd,[126,3,4,76,0,2],timeout)
                    os.write(fd,frame([126,3,4,0,mode,0,10]))
                async def wait_state(wanted):
                    for _ in range(100):
                        s=await call("status")
                        assert s["passive_expiry_until_ms"]==bound,s
                        if s["state"]==wanted:
                            return s
                        await asyncio.sleep(.035)
                    raise AssertionError((wanted,s))
                if explicit:
                    if expiry=="physical_exit_nozero":
                        quiet(fd,2)
                    await mode_poll(0 if expiry=="physical_exit_native" else 2 if expiry=="physical_exit_wrong" else 1)
                    if expiry in ("physical_exit_wrong","physical_exit_loss"):
                        await wait_state("FAULT_LOCKED")
                        quiet(fd,.5)
                        print("P2 REFUSED OFF WITHOUT VALID LOCAL EVIDENCE PASS",expiry)
                        return
                    if expiry=="physical_exit_gap":
                        quiet(fd,.85)
                        await wait_state(phase)
                    if expiry!="physical_exit_native":
                        await asyncio.to_thread(expect,fd,[126,16,4,76,0,1,2,0,0],4)
                        if expiry=="physical_exit_unknown":
                            s=await wait_state("FAULT_LOCKED")
                            assert s["exit_probe"]["sent"] and not s["exit_probe"]["acknowledged"],s
                            quiet(fd,.5)
                            print("P2 MISSING EXIT ACK LOCKED, NO REPLAY PASS")
                            return
                        os.write(fd,frame([126,16,4,76,0,1]))
                        if expiry=="physical_exit_late":
                            await mode_poll(1)
                            await asyncio.sleep(.25)
                            s=await wait_state(phase)
                            assert s["exit_probe"]["reg1100_raw"]==1 and s["exit_probe"]["acknowledged"],s
                        await mode_poll(0)
                else:
                    await mode_poll(1,14)
                    await asyncio.sleep(.25)
                    s=await wait_state(phase)
                    assert s["expiry_probe"]["reg1100_raw"]==1 and s["expiry_probe"]["reg1101_raw"]==10,s
                    await mode_poll(0)
                if expiry=="physical_exit_no_hmi":
                    await asyncio.sleep(.6)
                    s=await wait_state(phase)
                    assert s["exit_probe"]["reg1100_raw"]==0 and s["exit_probe"]["acknowledged"],s
                    await mode_poll(0,24)  # refresh only the FC03 proof
                    await asyncio.sleep(.15)
                    s=await wait_state(phase)
                    assert s["exit_probe"]["reads"]==3,s
                    assert (await call("revoke",{"boot":boot}))["state"]=="FAULT_LOCKED"
                    quiet(fd,.5)
                    print("P2 RAW ONLY, LATE HMI WAIT AND LOCAL REVOKE PASS")
                    return
                # The HMI event alone never releases. Require another actual
                # native FC03 response, including the case of a relapse.
                await mode_poll(1 if expiry=="physical_exit_relapse" else 0)
                if expiry=="physical_exit_relapse":
                    await wait_state("FAULT_LOCKED")
                    quiet(fd,.5)
                    print("P2 RETURN RELAPSE LOCKED PASS")
                    return
                s=await wait_state("EXIT_OBSERVED" if explicit else "EXPIRY_OBSERVED")
                proof=s["exit_probe" if explicit else "expiry_probe"]
                assert proof["reg1100_raw"]==0 and proof["reg1101_raw"]==10 and int(proof["associated_request"])>0,s
                assert int(proof["last_one_ms"]) < int(proof["first_zero_ms"]) < int(proof["receiver_read_at_ms"]),proof
                if explicit:
                    skipped=expiry=="physical_exit_native"
                    assert proof["already_native"] is skipped and proof["acknowledged"] is not skipped,s
                    assert proof["sent"] is not skipped,s
                    assert proof["zero_effect_observed"] is (expiry!="physical_exit_nozero"),s
                    assert int(s["exit_write_until_ms"])<int(bound),s
                assert not (await call("submit_zero",zero_payload))["accepted"]
                quiet(fd,.4)
                if expiry=="physical_exit":
                    assert (await call("revoke",{"boot":boot}))["state"]=="FAULT_LOCKED"
                    quiet(fd,.3)
                print("P2 RETURN PASS",expiry,s["state"],proof)
                return
        elif handover=="prewire":
            # Host-only precise interleaving: the observation reserve shrinks
            # after queue acceptance and before transmission. The real hub
            # must deny the pre-wire request and deliver exactly on_not_sent.
            await source_state("source_handover")
            for _ in range(50):
                st=await call("status")
                if st["host_handover_retire_count"]:
                    break
                await asyncio.sleep(.01)
            assert st["host_handover_retire_count"]==1 and st["state"]=="ENTRY",st
            quiet(fd,.12)
            packet("b"*32,max(start+1,int(time.time())-1))
            await source_state("snapshot_complete_current")
            for reg,value in ((1101,10),(1104,1),(1105,5),(1110,850),(1109,0),(1100,1)):
                pair(reg,value)
        elif handover:
            # First command is already on the wire. Introduce the real
            # independent HA token before its packet/ACK. The still fresh
            # coherent frame permits the next read without requiring lockstep.
            expect(fd,[126,16,4,0x4d,0,1,2,0,10])
            if handover=="invalid":
                client.send_home_assistant_state("sensor.ems_p2_observation","packet","bad-packet")
                for _ in range(30):
                    status=await call("status")
                    if status["state"]=="FAULT_LOCKED":
                        break
                    await asyncio.sleep(.01)
                assert status["state"]=="FAULT_LOCKED",status
                os.write(fd,frame([126,16,4,0x4d,0,1]))
                quiet(fd,.25)
                print("P2 REAL SOURCE INVALID DURING ENTRY: NO FURTHER TX")
                return
            heartbeat("b"*32)
            await source_state("source_handover")
            os.write(fd,frame([126,16,4,0x4d,0,1]))
            # No forced pause: the original accepted frame is still fresh.
            expect(fd,[126,3,4,0x4d,0,1])
            packet("b"*32,max(start+1,int(time.time())-1))
            await source_state("snapshot_complete_current")
            # Opposite delivery order during the correlated FC03 response.
            packet("c"*32,int(time.time()))
            await source_state("source_handover")
            os.write(fd,frame([126,3,2,0,10]))
            # Next write does not wait for the separately published token.
            write(1104,1)
            heartbeat("c"*32)
            await source_state("snapshot_complete_current")
            read(1104,1)
            for reg,value in ((1105,5),(1110,850),(1109,0),(1100,1)):
                pair(reg,value)
        else:
            for reg,value in ((1101,10),(1104,1),(1105,5),(1110,850),(1109,0),(1100,1)):
                pair(reg,value)
        if not physical:
            read(1101,9)
        # No positive charge before the separate synthetic zero observation.
        quiet(fd,.05)
        if not zero:
            # Candidate 15 W/LSB, floor(500/15)=33. This is a dummy word,
            # never a claim about the direction or scale on real hardware.
            raw=65536-33 if power500 else 65496
            if power500=="ambiguous":
                await asyncio.to_thread(expect,fd,[126,16,4,85,0,1,2,raw>>8,raw&255])
                # Deliberately omit the write ACK. No second positive TX.
                for _ in range(100):
                    status=await call("status")
                    if status["state"]=="FAULT_LOCKED":
                        break
                    await asyncio.sleep(.05)
                assert status["state"]=="FAULT_LOCKED",status
                assert not (await call("submit",payload))["accepted"]
                assert not (await call("prepare",scope))["accepted"]
                quiet(fd,.5)
                print("P3 500 W AMBIGUOUS WRITE: no retry, locked")
                return
            pair(1109,raw)
        expected="EXPIRY_OBSERVATION" if expiry else "ZERO_HOLD" if zero else "ACTIVE"
        for _ in range(30):
            status=await call("status")
            if status["state"]==expected:
                break
            await asyncio.sleep(.04)
        assert status["state"]==expected and not status["physical_effect_verified"],status
        if handover:
            # Entire actual dummy entry completed with only one transmitted
            # instance of every operation (expect() would reject duplicates).
            assert status["last_accepted"]["deadline"]==ticket["deadline"],status
            quiet(fd,.25)
            if handover=="prewire":
                assert status["host_handover_retire_count"]==1,status
                print("P2 EXACT PRE-WIRE DENIAL + UNSENT CALLBACK + FULL ENTRY PASS")
            else:
                print("P2 REAL SOURCE HANDOVER BOTH ORDERS + FULL ZERO ENTRY PASS")
            return
        if expiry:
            bound=status["passive_expiry_until_ms"]
            assert 0 < int(bound)-int(status["receiver_now_ms"]) < 300000,status
            refresh=dict(boot=boot,challenge=ticket["challenge"],sequence="1")
            assert not (await call("refresh_zero",refresh))["accepted"]
            quiet(fd,.25) # raw native observation can precede physical evidence
            assert (await call("status"))["state"]=="EXPIRY_OBSERVATION"
            terminal="EXPIRY_OBSERVED" if expiry in ("verified","physical","physical_slow") else "FAULT_LOCKED"
            if expiry in ("verified","physical","physical_slow"):
                # Wait for the single, expiry-only read after the dummy
                # watchdog interval. No writes may appear on this PTY.
                assert await asyncio.to_thread(lambda: bool(select.select([fd],[],[],12)[0]))
                expect(fd,bytes([126,3,0x04,0x4c,0,2]))
                if slow:
                    await asyncio.sleep(1.35)
                os.write(fd,frame(bytes([126,3,4,0,0,0,0])))
                if physical:
                    await asyncio.to_thread(expect,fd,[126,3,4,76,0,2],8)
                    if slow:
                        await asyncio.sleep(1.35)
                    os.write(fd,frame([126,3,4,0,0,0,0]))
            for _ in range(260):
                status=await call("status")
                assert status["passive_expiry_until_ms"]==bound,status
                if status["state"]==terminal:
                    break
                assert status["state"]=="EXPIRY_OBSERVATION",status
                await asyncio.sleep(.05)
            assert status["state"]==terminal and not status["physical_native_verified"],status
            if expiry in ("verified","physical","physical_slow"):
                assert status["expiry_probe"]["reg1100_raw"]==0 and status["expiry_probe"]["reg1101_raw"]==0,status
                assert not status["expiry_probe"]["physical_effect_verified"],status
            assert not (await call("refresh_zero",refresh))["accepted"]
            assert not (await call("prepare_zero",scope))["accepted"]
            quiet(fd,.5) # no automatic refresh, exit or positive command
            print("P2 AUTONOMOUS EXPIRY PASS:",expiry,terminal)
            return
        if zero:
            quiet(fd,.6) # no automatic positive demand or refresh
            refresh=dict(boot=boot,challenge=ticket["challenge"],sequence="1")
            assert not (await call("refresh_zero",dict(refresh,sequence="2")))["accepted"]
            assert (await call("refresh_zero",refresh))["accepted"]
            pair(1101,10) # readback 10 is permitted by dummy countdown
            for _ in range(30):
                status=await call("status")
                if status["state"]=="ZERO_HOLD":
                    break
                await asyncio.sleep(.04)
            assert status["state"]=="ZERO_HOLD",status
            assert not (await call("refresh_zero",refresh))["accepted"]
            quiet(fd,.6)
        obs=status["local_observations"]
        assert obs["remote_mode_seen"] and obs["remote_mode_raw"] == 1 and obs["watchdog_raw"] == (10 if zero else 9), obs
        mode_request=obs["mode_request"]
        assert (await call("status"))["local_observations"]["mode_request"] == mode_request
        receipt=status["last_accepted"]
        for field in ("boot","challenge","sequence","deadline","owner","generation","session","revisions"):
            assert receipt[field]==payload[field],(field,receipt,payload)
        assert receipt["state_is_observation_not_event_time"]
        assert not (await call(submit_name,zero_payload if zero else payload))["accepted"]
        assert not (await call("revoke",{"boot":wrong_boot}))["accepted"]
        if power500=="loss":
            # The host injects loss of qualified evidence while active.
            # No qualified stop write is available in this scenario.
            for _ in range(110):
                status=await call("status")
                if status["state"]=="FAULT_LOCKED":
                    break
                await asyncio.sleep(.05)
            assert status["state"]=="FAULT_LOCKED",status
            assert not (await call("submit",payload))["accepted"]
            assert not (await call("prepare",scope))["accepted"]
            quiet(fd,.5)
            print("P3 500 W LOSS: no refresh/replay, native return NOT proven")
            return
        if power500=="deadline":
            # Accelerated test-only deadline; one OFF from the existing
            # revoke path, never a new/renewed charge ticket.
            await asyncio.to_thread(expect,fd,[126,16,4,76,0,1,2,0,0],8)
            os.write(fd,frame([126,16,4,76,0,1]))
            read(1100,0)
        else:
            revoked=await call("revoke",{"boot":boot})
            assert revoked["accepted"] and revoked["reason"]=="REVOKED_LOCAL_ONLY" and revoked["state"]=="EXIT",revoked
            pair(1100,0)
        for _ in range(30):
            status=await call("status")
            if status["state"]=="NATIVE":
                break
            await asyncio.sleep(.04)
        assert status["state"]=="NATIVE" and not status["physical_native_verified"],status
        assert status["local_observations"]["remote_mode_raw"] == 0, status
        assert not (await call("prepare",scope))["accepted"]
        quiet(fd,.5)
        print("P3 500 W DUMMY RTU PASS: "+power500 if power500 else
              "P2 DRIVER PASS: zero only, one refresh, explicit exit" if zero else
              "M3B NATIVE API PASS: actual dummy FC16/FC03 staged entry, synthetic effect, explicit exit, invalid/replayed requests rejected")
    finally:
        if refresh_task:
            refresh_task.cancel()
            await asyncio.gather(refresh_task,return_exceptions=True)
        await client.disconnect()


if os.path.lexists(LINK):
    raise RuntimeError("refusing existing PTY path")
program=Path(sys.argv[1]).resolve(strict=True)
master,slave=pty.openpty()
os.symlink(os.ttyname(slave),LINK)
try:
    with tempfile.NamedTemporaryFile() as logs:
        expiry=next((a.split("=",1)[1] for a in sys.argv[2:] if a.startswith("--expiry=")),None)
        env=os.environ.copy()
        env.pop("EMS_P2_EXPIRY_CASE",None)
        env.pop("EMS_P2_HANDOVER_CASE",None)
        env.pop("EMS_P3_500_CASE",None)
        env.pop("EMS_P3_DISCHARGE_CASE",None)
        discharge=next((x.split("=",1)[-1] for x in sys.argv[2:] if x.startswith("--discharge")),None)
        if discharge: env["EMS_P3_DISCHARGE_CASE"]=discharge
        power500=next((a.split("=",1)[1] for a in sys.argv[2:] if a.startswith("--power500=")),None)
        if power500:
            assert power500 in ("normal","deadline","loss","ambiguous")
            env["EMS_P3_500_CASE"]=power500
        handover=next((a.split("=",1)[1] for a in sys.argv[2:] if a.startswith("--handover=")),None)
        if expiry: env["EMS_P2_EXPIRY_CASE"]=expiry
        if handover: env["EMS_P2_HANDOVER_CASE"]=handover
        proc=subprocess.Popen(["stdbuf","-oL","-eL",str(program)],stdout=logs,stderr=subprocess.STDOUT,env=env)
        try:
            asyncio.run(scenario(master,zero=bool(expiry or handover) or '--zero' in sys.argv[2:],
                                 expiry=expiry,handover=handover,power500=power500,discharge=discharge))
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
            print(Path(logs.name).read_text(errors="replace"))
finally:
    LINK.unlink()
    os.close(master)
    os.close(slave)
