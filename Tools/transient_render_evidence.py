"""Join public draw/dispatch operands to submitted commands and native descriptors."""

from check_gpu_alias_handoffs import descriptor_context, vulkan_record
from gpu_sync import one, require, select


def previous(rows, tag, event, **fields):
    matches = [r for r in select(rows, tag, **fields) if r["serial"] < event["serial"]]
    require(matches, f"event {event['serial']}: no prior {tag} {fields}")
    return matches[-1]


def check_dx_image(rows, bound, handle):
    require((bound["obj"], bound["internal"], bound["mip"], bound["mips"], bound["layer"],
             bound["layers"], bound["aspect"]) == (handle, 1, 0, 1, 0, 1, 0),
            f"event {bound['serial']}: wrong logical image or subresource")
    native = one(select(rows, "iv_bind", res=bound["res"]), "placed D3D12 image")
    require((bound["heap"], bound["begin"], bound["end"]) ==
            (native["heap"], native["start"], native["start"] + native["size"]), "image heap interval")


def vk_operand(rows, handle, kind, external):
    if external:
        return one(select(rows, "bind", kind=kind, external=1, wrapper=handle), "external Vulkan operand")
    h = one(select(rows, "graph_handle", kind=kind, handle=handle), "Vulkan logical operand")
    bound = one(select(rows, "bind", kind=kind, external=0, obj=h["obj"]), "Vulkan native operand")
    backing = one(select(rows, "effective", obj=h["obj"], res=bound["res"]), "effective Vulkan operand")
    require((bound["heap"], bound["start"], bound["end"]) ==
            (backing["heap"], backing["base"] + backing["offset"], backing["base"] + backing["offset"] + backing["size"]),
            "Vulkan operand bounds")
    return bound


def check_vk_view(rows, event, res, view):
    v = previous(rows, "native_image_view", event, view=view)
    # VkImageViewType 2D, VK_FORMAT_R32G32B32A32_SFLOAT and COLOR aspect.
    require((v["res"], v["type"], v["format"], v["mip"], v["mips"], v["layer"], v["layers"], v["aspect"]) ==
            (res, 1, 109, 0, 1, 0, 1, 1), f"event {event['serial']}: wrong native image view or range")


def check_vk_render_pass(t, begin, load, store, format):
    rp = begin["rp"]
    history = [r for r in t.events if r["tag"] in ("rp_create", "rp_destroy") and
               r["rp"] == rp and r["serial"] < begin["serial"]]
    require(rp and history and history[-1]["tag"] == "rp_create", "missing/live Vulkan render pass creation")
    created = history[-1]
    lifetime = [r for r in t.events if r.get("rp") == rp and created["serial"] < r["serial"] < begin["serial"]]
    descriptions = select(lifetime, "rp_attachment")
    require(sorted(a["slot"] for a in descriptions) == list(range(created["attachments"])),
            "Vulkan render pass attachment description inventory")
    ref = one(select(lifetime, "rp_color", subpass=0, slot=begin["slot"]), "Vulkan color attachment reference")
    a = one(select(descriptions, "rp_attachment", slot=ref["attachment"]), "native render pass attachment")
    require(ref["attachment"] == begin["slot"] and ref["layout"] == 2 and
            (a["load"], a["store"], a["format"], a["samples"]) == (load, store, format, 1) and
            (begin["load"], begin["store"]) == (a["load"], a["store"]), "Vulkan actual render pass clear/load/store/format")
    return a


def vk_updated(t, rows, command, table, slot, dtype):
    require(command["tag"] in ("graphics_descriptor", "descriptor") and command["table"] == table and
            t.command(command)["queue"], "descriptor set was not bound on the submitted command")
    allocated = previous(t.events, "descriptor_alloc", command, table=table)
    require(command["slot"] == allocated["slot"], "wrong Vulkan bound set index")
    written = previous(rows, "descriptor_update", command, table=table, binding=slot, element=0)
    require(allocated["serial"] < written["serial"] and written["type"] == dtype,
            "wrong Vulkan descriptor type or allocation generation")
    return written


def check_vk_table(t, rows, command, table):
    """Reconcile each assembled shader argument with vkUpdateDescriptorSets and the bound set."""
    allocated = previous(t.events, "descriptor_alloc", command, table=table)
    require(command["slot"] == allocated["slot"] and command["table"] == table and t.command(command)["queue"],
            "Vulkan update on a different set index/bind")
    types = {"uniform": (6, ("res", "offset", "size")), "storage": (7, ("res", "offset", "size")),
             "sampled_view": (2, ("view", "layout"))}
    latest, writes = {}, {}
    for r in rows:
        if not (r.get("table") == table and allocated["serial"] < r["serial"] < command["serial"]):
            continue
        if r["tag"] in types:
            latest[r["binding"], r["element"]] = r
        elif r["tag"] == "descriptor_update":
            writes[r["binding"], r["element"]] = r
    require(latest and latest.keys() == writes.keys(), "Vulkan descriptor update/bind slot inventory")
    for key, p in latest.items():
        dtype, fields = types[p["tag"]]
        w = writes[key]
        require(p["serial"] < w["serial"] and w["type"] == dtype and all(p[k] == w[k] for k in fields),
                f"Vulkan descriptor update differs from prepared {p['tag']} at slot {key}")
    return writes


def raster(t, rows, local, missing):
    logical = [o for o in local if o["op"] in ("clearDraw", "loadDraw")]
    result, seen, commands = [], set(), {}
    views = {}
    for event in rows:
        if "cmd" not in event:
            continue
        context = commands.setdefault(event["cmd"], [])
        if event["tag"] != "draw":
            context.append(event)
            continue
        require(t.command(event)["q"] == 1, "draw must be submitted on Direct")
        begins = select(context, "rt_begin")
        begin = one(begins, "native render pass begin") if begins else None
        if t.api == "d3d12":
            pass_id = event["pass"]
            target = one(select(context, "bind", kind=2, usage=4, write=1), "render target binding")
            vertex = one(select(context, "bind", kind=1, usage=8, write=0, internal=0), "vertex binding")
            require(target["batch"] == vertex["batch"] == event["batch"] and target["seq"] < vertex["seq"] < event["seq"],
                    "render target/vertex/draw command order")
            op = logical[pass_id]
            check_dx_image(rows, target, op["destination"])
            v = previous(t.events, "pool_buffer", vertex, obj=op["source"])
            require((vertex["obj"], vertex["res"], vertex["offset"], vertex["size"]) ==
                    (op["source"], v["res"], v["offset"], v["size"]), "wrong native vertex operand")
            if begin:
                require((event["indexed"], event["count"], event["instances"]) == (0, 3, 1), "D3D12 native draw extent")
                view = previous(rows, "rtv_2d", begin, view=begin["view"])
                # D3D12 BEGINNING_ACCESS_TYPE_CLEAR=2, PRESERVE=1. Ending PRESERVE=1.
                require((begin["pass"], begin["batch"], begin["slot"], begin["load"], begin["store"]) ==
                        (pass_id, event["batch"], 0, 2 if op["op"] == "clearDraw" else 1, 1) and
                        (view["res"], view["mip"], view["plane"], view["format"]) == (target["res"], 0, 0, 2),
                        f"pass {pass_id}: D3D12 render pass attachment/clear/load/store")
        else:
            target = one(select(context, "attachment"), "Vulkan render target")
            vertex = one(select(context, "vertex"), "Vulkan vertex binding")
            if begin:
                pass_id = begin["pass"]
                op = logical[pass_id]
            else:
                # Older traces can prove a draw on each image for each clear flag.
                # They lack the render pass ordinal and the full load operation.
                candidates = [(i, o) for i, o in enumerate(logical)
                              if (o["op"] == "clearDraw") == target["clear"] and
                              vk_operand(rows, o["destination"], 2, False)["res"] == target["res"]]
                pass_id, op = one(candidates, "logical attachment and clear flag")
            image = vk_operand(rows, op["destination"], 2, False)
            require(target["res"] == image["res"] and target["slot"] == target["owner"] == 0 and target["view"] and
                    target["clear"] == (op["op"] == "clearDraw") and
                    views.setdefault(image["res"], target["view"]) == target["view"] and
                    vk_operand(rows, op["source"], 1, True)["res"] == vertex["res"] and
                    (event["indexed"], event["count"], event["instances"]) == (0, 3, 1), "Vulkan attachment/vertex/draw")
            attachment_use = one(select(rows, "use", res=image["res"], batch=vulkan_record(t, event)["batch"],
                                        kind=2, q=1), "submitted attachment use")
            require(attachment_use["write"] == 1 and attachment_use["access"] & 256, "Vulkan color attachment write")
            if begin:
                fb = previous(t.events, "fb_bind", begin, fb=begin["fb"], index=0)
                require(not any(fb["serial"] < d["serial"] < begin["serial"] for d in
                                select(t.events, "fb_destroy", fb=begin["fb"])), "Vulkan framebuffer already destroyed")
                require(fb["view"] == begin["view"] == target["view"] and
                        (begin["slot"], begin["load"], begin["store"]) == (0, int(op["op"] == "clearDraw"), 0),
                        "Vulkan framebuffer/clear/load/store")
                check_vk_view(rows, begin, image["res"], begin["view"])
                check_vk_render_pass(t, begin, int(op["op"] == "clearDraw"), 0, 109)
        require(0 <= pass_id < len(logical) and pass_id not in seen, "duplicate/unexpected raster pass")
        seen.add(pass_id)
        if not begin:
            missing.add("native render pass load/store and RTV view" if t.api == "d3d12"
                        else "native render pass ordinal, load/store and view subresources")
        result.append(dict(passId=pass_id, operation=op["op"], object=op["destination"], resource=target["res"],
                           bindingEvent=target["serial"], beginEvent=begin["serial"] if begin else None,
                           drawEvent=event["serial"]))
        context.clear()
    require(len(seen) == len(logical), "missing native raster pass")
    return result


def dx_buffer(t, rows, bound, handle, width, internal):
    if internal:
        allocation = one(select(rows, "gbuffer", obj=handle), "logical D3D12 buffer slice")
        base = allocation["base"]
    else:
        allocation = previous(t.events, "pool_buffer", bound, obj=handle)
        base = allocation["offset"]
    require((bound["obj"], bound["res"], bound["internal"], bound["offset"], bound["size"]) ==
            (handle, allocation["res"], int(internal), base, width) and width == allocation["size"],
            f"event {bound['serial']}: wrong native buffer object/range")
    return allocation["stride"]


def dx_descriptor(t, rows, table, bound, stride, slot, missing):
    writes = select(rows, "table_buffer_copy", table=table, slot=slot)
    if not writes:
        missing.add("D3D12 shader-visible descriptor copies")
        return
    w = one(writes, "D3D12 table slot write")
    copied = previous(rows, "gbview" if bound["internal"] else "external_view_copy", w, dest=w["dest"])
    require((copied["obj"], copied["res"], copied["srv"], w["uav"]) ==
            (bound["obj"], bound["res"], 1-bound["write"], bound["write"]) and w["serial"] < bound["serial"],
            "D3D12 table slot buffer source/type")
    desc = previous(t.events, "pool_uav" if w["uav"] else "pool_srv", copied, handle=copied["source"])
    require((desc["res"], desc["first"] * desc["stride"], desc["count"] * desc["stride"], desc["stride"]) ==
            (bound["res"], bound["offset"], bound["size"], stride), "D3D12 native structured descriptor range")


def vk_storage(t, rows, dispatch, table, slot, bound, width, write):
    desc = one(select(rows, "storage", table=table, binding=slot, element=0), "Vulkan storage table slot")
    use = one(select(rows, "use", kind=1, res=bound["res"], batch=vulkan_record(t, dispatch)["batch"],
                     q=t.command(dispatch)["q"]), "Vulkan submitted storage use")
    base = bound.get("start", bound.get("begin"))
    require(desc["serial"] < dispatch["serial"] and (desc["res"], desc["offset"], desc["size"]) ==
            (bound["res"], 0, 2**64-1) and (use["write"], use["access"]) == (write, 96 if write else 32)
            and bound["end"] - base >= width, "Vulkan storage descriptor object/type/range")


def operands(t, g, local, logical, dispatches, queue_case):
    rows = [r for r in t.events if r["g"] == g]
    missing = set()
    draws = raster(t, rows, local, missing)
    arguments = []
    for op, event in zip(logical, dispatches):
        if queue_case:
            continue  # These external descriptors and their cross-graph producers are joined by logical_queue.
        context, table = descriptor_context(t, event)
        output = one(select(local, "op", op="output", destination=op["destination"]), "declared output")
        require(op["offset"] >= 0 and 0 < op["bytes"] and op["offset"] + ((op["bytes"]+3)//4)*4 <= output["bytes"],
                "shader write interval outside output buffer")
        image = op["op"] == "sample"
        source = one(select(local, "op", op="image" if image else "alloc", destination=op["source"]), "declared input")
        if t.api == "d3d12":
            bound = select(context, "bind", stages=32)
            require(len(bound) == 2, "D3D12 shader argument count")
            read = one(select(bound, "bind", kind=2 if image else 1, usage=1, write=0), "shader SRV")
            write = one(select(bound, "bind", kind=1, usage=2, write=1), "shader UAV")
            require(read["batch"] == write["batch"] == event["batch"] and max(read["seq"], write["seq"]) < event["seq"],
                    "compute bindings and dispatch command order")
            if image:
                check_dx_image(rows, read, op["source"])
                copied = select(rows, "table_image_copy", table=table, slot=1)
                if copied:
                    w = one(copied, "sampled SRV slot")
                    desc = previous(rows, "srv_2d", w, view=w["source"])
                    require(w["uav"] == 0 and w["serial"] < event["serial"] and
                            (desc["res"], desc["mip"], desc["mips"], desc["plane"], desc["format"]) ==
                            (read["res"], 0, 1, 0, 2), "D3D12 sampled image descriptor object/format/range")
                else:
                    missing.add("D3D12 sampled image descriptor copy")
            else:
                stride = dx_buffer(t, rows, read, op["source"], source["bytes"], True)
                dx_descriptor(t, rows, table, read, stride, 1, missing)
            stride = dx_buffer(t, rows, write, op["destination"], output["bytes"], False)
            dx_descriptor(t, rows, table, write, stride, 2, missing)
            copied_args = select(rows, "table_image_copy", table=table) + select(rows, "table_buffer_copy", table=table)
            if copied_args:
                require(sorted((r["slot"], r["uav"]) for r in copied_args) == [(1, 0), (2, 1)],
                        "D3D12 shader-visible descriptor slot inventory")
        else:
            read = vk_operand(rows, op["source"], 2 if image else 1, False)
            write = vk_operand(rows, op["destination"], 1, True)
            vk_storage(t, rows, event, table, 2, write, output["bytes"], 1)
            require(len(select(rows, "storage", table=table)) == (1 if image else 2), "Vulkan storage slot inventory")
            if image:
                shader_use = one(select(rows, "use", kind=2, res=read["res"], q=t.command(event)["q"],
                                        batch=vulkan_record(t, event)["batch"]), "sampled image use")
                require((shader_use["write"], shader_use["access"]) == (0, 32), "image shader read")
                sampled = select(rows, "sampled_view", table=table, binding=1, element=0)
                if sampled:
                    desc = one(sampled, "Vulkan sampled image descriptor")
                    require(len(select(rows, "sampled_view", table=table)) == 1 and
                            desc["layout"] == 5 and desc["serial"] < event["serial"], "Vulkan shader-read-only layout/slot")
                    check_vk_view(rows, desc, read["res"], desc["view"])
                else:
                    missing.add("Vulkan sampled image descriptor write")
            else:
                vk_storage(t, rows, event, table, 1, read, source["bytes"], 0)
            if select(rows, "descriptor_alloc", table=table):
                bound_set = one(select(context, "descriptor", table=table), "Vulkan compute descriptor set bind")
                check_vk_table(t, rows, bound_set, table)
            else:
                missing.add("Vulkan actual descriptor set updates")
        require(image or (0 < op["bytes"] <= source["bytes"]), "shader read outside logical input")
        arguments.append(dict(operation=op["op"], dispatchEvent=event["serial"], table=table,
                              source=op["source"], nativeSource=read["res"], destination=op["destination"],
                              nativeDestination=write["res"], logicalWriteOffset=op["offset"], logicalBytes=op["bytes"]))
    return dict(draws=draws, arguments=arguments, missingNative=sorted(missing))
