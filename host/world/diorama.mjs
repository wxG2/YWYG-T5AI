import * as THREE from "./three.module.min.js";

const START_ANGLE = .60;
const SHALLOW_LENS = 12;
const WORLD_LENS = 32;
const ALTITUDE = .63;
const TAU = Math.PI * 2;
const HALF_PI = Math.PI / 2;

function randomSource(seed) {
  return () => {
    seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0;
    return seed / 4294967296;
  };
}

function paintTexture(size, paint) {
  const canvas = document.createElement("canvas");
  canvas.width = canvas.height = size;
  paint(canvas.getContext("2d"), size);
  const texture = new THREE.CanvasTexture(canvas);
  texture.colorSpace = THREE.SRGBColorSpace;
  return texture;
}

function roundedSlab(width, depth, height, bevel, material) {
  const x = width / 2 - bevel;
  const z = depth / 2 - bevel;
  const radius = .19;
  const shape = new THREE.Shape();
  shape.moveTo(-x + radius, -z);
  shape.lineTo(x - radius, -z);
  shape.quadraticCurveTo(x, -z, x, -z + radius);
  shape.lineTo(x, z - radius);
  shape.quadraticCurveTo(x, z, x - radius, z);
  shape.lineTo(-x + radius, z);
  shape.quadraticCurveTo(-x, z, -x, z - radius);
  shape.lineTo(-x, -z + radius);
  shape.quadraticCurveTo(-x, -z, -x + radius, -z);
  const geo = new THREE.ExtrudeGeometry(shape, {
    depth: height - 2 * bevel, bevelEnabled: true, bevelThickness: bevel,
    bevelSize: bevel, bevelSegments: 2, curveSegments: 5,
  });
  const slab = new THREE.Mesh(geo, material);
  slab.rotation.x = -HALF_PI;
  slab.position.y = bevel;
  return slab;
}

function cappedRoof(width, depth, rise) {
  const shape = new THREE.Shape();
  shape.moveTo(-depth / 2, 0);
  shape.lineTo(0, rise);
  shape.lineTo(depth / 2, 0);
  shape.closePath();
  const roof = new THREE.ExtrudeGeometry(shape, {depth: width, bevelEnabled: false});
  roof.translate(0, 0, -width / 2);
  roof.rotateY(HALF_PI);
  return roof;
}

export class Diorama {
  constructor(canvas, compass) {
    this.canvas = canvas;
    this.compass = compass;
    this.scene = new THREE.Scene();
    this.camera = new THREE.PerspectiveCamera(SHALLOW_LENS, 1, .1, 150);
    this.cameraTarget = new THREE.Vector3(0, -.38, 0);
    this.outward = new THREE.Vector3();
    this.right = new THREE.Vector3();
    this.up = new THREE.Vector3();
    this.offset = new THREE.Vector3();
    this.renderer = new THREE.WebGLRenderer({canvas, alpha: true, antialias: true});
    this.renderer.setPixelRatio(Math.min(window.devicePixelRatio, 1.65));
    this.renderer.shadowMap.enabled = true;
    this.renderer.shadowMap.type = THREE.PCFShadowMap;
    this.renderer.shadowMap.autoUpdate = false;

    const sky = new THREE.HemisphereLight(0xf9f5e7, 0x87927d, 1.9);
    this.scene.add(sky);
    const sun = new THREE.DirectionalLight(0xffe8c8, 1.9);
    sun.position.set(-9, 15, 8);
    sun.castShadow = true;
    sun.shadow.mapSize.set(1024, 1024);
    Object.assign(sun.shadow.camera, {left: -14, right: 14, top: 13, bottom: -13, near: 1, far: 40});
    sun.shadow.normalBias = .025;
    sun.shadow.bias = -.00025;
    this.scene.add(sun);

    this.angle = this.targetAngle = START_ANGLE;
    this.animate = true;
    this.time = 0;
    this.lastFrame = 0;
    this.frameId = 0;
    this.textures = new Map();
    this.materials = new Map();
    this.cube = new THREE.BoxGeometry(1, 1, 1);
    this.facet = new THREE.IcosahedronGeometry(1, 1);
    this.plane = new THREE.PlaneGeometry(1, 1);
    this.mapRoot = new THREE.Group();
    this.objects = new THREE.Group();
    this.markers = new THREE.Group();
    this.scene.add(this.mapRoot, this.objects, this.markers);
    this.raycaster = new THREE.Raycaster();
    this.resize = new ResizeObserver(() => this.requestFrame());
    this.resize.observe(canvas);
  }

  material(color) {
    if (!this.materials.has(color)) {
      this.materials.set(color, new THREE.MeshLambertMaterial({color}));
    }
    return this.materials.get(color);
  }

  block(parent, color, x, y, z, sx, sy, sz) {
    const mesh = new THREE.Mesh(this.cube, this.material(color));
    mesh.position.set(x, y, z);
    mesh.scale.set(sx, sy, sz);
    mesh.castShadow = true;
    mesh.receiveShadow = true;
    parent.add(mesh);
    return mesh;
  }

  rounded(parent, color, width, depth, height, bevel, y) {
    const slab = roundedSlab(width, depth, height, bevel, this.material(color));
    slab.position.y += y;
    slab.castShadow = slab.receiveShadow = true;
    parent.add(slab);
    return slab;
  }

  flat(parent, material, x, y, z, width, depth) {
    const mesh = new THREE.Mesh(this.plane, material);
    mesh.rotation.x = -HALF_PI;
    mesh.position.set(x, y, z);
    mesh.scale.set(width, depth, 1);
    mesh.receiveShadow = true;
    parent.add(mesh);
    return mesh;
  }

  tree(x, z, variant) {
    this.block(this.mapRoot, 0x614630, x, .39, z, .16, .79, .18);
    const colors = [0x38644d, 0x64885b, 0x83a26a, 0x4d7959];
    const clusters = [[0, 1.28, 0, .61], [-.33, 1.04, -.13, .47], [.31, 1.15, .14, .51],
      [-.18, 1.22, .23, .46], [.07, 1.60 + variant * .065, -.12, .43]];
    for (const [i, [dx, height, dz, size]] of clusters.entries()) {
      const bush = new THREE.Mesh(this.facet, this.material(colors[(variant + i) % colors.length]));
      bush.position.set(x + dx, height, z + dz);
      bush.scale.set(size, size * 1.08, size);
      bush.rotation.y = variant + i;
      bush.castShadow = true;
      bush.receiveShadow = true;
      this.mapRoot.add(bush);
    }
  }

  cottage(x, z, width, depth) {
    const building = new THREE.Group();
    building.position.set(x, 0, z);
    this.mapRoot.add(building);
    this.block(building, 0x918573, 0, .11, 0, width, .22, depth);
    this.block(building, 0xf2d6a2, 0, .96, 0, width - .16, 1.65, depth - .16);
    for (const side of [-1, 1]) {
      for (const end of [-1, 1]) {
        this.block(building, 0x77513c, side * (width / 2 - .09), .98,
          end * (depth / 2 - .09), .13, 1.65, .13);
      }
      this.block(building, 0xb28657, 0, .34, side * (depth / 2 - .077), width - .05, .13, .08);
    }
    const roof = new THREE.Mesh(cappedRoof(width + .29, depth + .31, .83), this.material(0xad5e45));
    roof.position.y = 1.75;
    roof.castShadow = roof.receiveShadow = true;
    building.add(roof);
    const slope = Math.atan2(.83, (depth + .31) / 2);
    for (const side of [-1, 1]) {
      const eave = this.block(building, 0x824537, 0, 1.75, side * (depth + .30) / 2, width + .32, .12, .09);
      eave.rotation.x = side * slope;
      for (let offset = 1; offset < 6; ++offset) {
        const t = offset / 6;
        const slat = this.block(building, offset % 2 ? 0xc47755 : 0xb6664b, 0,
          2.59 - t * .83, side * t * (depth + .31) / 2, width + .25, .035, .085);
        slat.rotation.x = side * slope;
      }
    }
    this.block(building, 0x8a4738, 0, 2.59, 0, width + .37, .10, .11);
    this.block(building, 0xa57e66, .59, 2.34, -.48, .28, .77, .32);
    this.block(building, 0x755748, .59, 2.73, -.48, .38, .13, .40);
    const wall = depth / 2 - .06;
    this.block(building, 0x795440, .48, .67, wall, .58, 1.07, .09);
    this.block(building, 0x9c6846, .48, .66, wall + .05, .42, .92, .05);
    this.block(building, 0xe9b568, .62, .64, wall + .09, .04, .04, .038);
    this.block(building, 0xc4b196, .48, .09, wall + .13, .67, .18, .23);
    const frontWindow = new THREE.Group();
    frontWindow.position.set(-.67, .99, wall);
    building.add(frontWindow);
    this.window(frontWindow);
    const sideWindow = new THREE.Group();
    sideWindow.position.set(width / 2 - .06, 1.04, .05);
    sideWindow.rotation.y = HALF_PI;
    building.add(sideWindow);
    this.window(sideWindow);
  }

  window(frame) {
    this.block(frame, 0x775545, 0, 0, 0, .61, .57, .09);
    this.block(frame, 0xf5c781, 0, 0, .06, .46, .41, .06);
    this.block(frame, 0xa87950, 0, 0, .10, .065, .45, .05);
    this.block(frame, 0xa87950, 0, 0, .10, .49, .055, .05);
    this.block(frame, 0x93684a, 0, -.30, .11, .66, .09, .22);
  }

  buildTerrain(map) {
    this.mapRoot.clear();
    this.fitPoints = [];
    this.fitBox(0, 0, map.cols + .2, map.rows + .2, -.9, .05);
    const grassTexture = paintTexture(128, (context, size) => {
      const random = randomSource(23);
      context.fillStyle = "#839b67";
      context.fillRect(0, 0, size, size);
      for (let i = 0; i < 8000; ++i) {
        context.fillStyle = i % 3 === 0 ? "#3d5c3b12" : "#f4eab00e";
        context.fillRect(random() * size, random() * size, .65 + random() * 1.3, .65 + random() * 1.3);
      }
    });
    grassTexture.wrapS = grassTexture.wrapT = THREE.RepeatWrapping;
    grassTexture.repeat.set(3, 2);
    const base = this.rounded(this.mapRoot, 0x755b48, map.cols + .06, map.rows + .06, .75, .14, -.87);
    base.scale.set(.988, 1, .978);
    this.rounded(this.mapRoot, 0x8f7455, map.cols + .13, map.rows + .13, .25, .08, -.39);
    const lawn = this.rounded(this.mapRoot, 0x78935e, map.cols + .18, map.rows + .18, .22, .06, -.22);
    const lawnTop = new THREE.MeshLambertMaterial({map: grassTexture});
    this.flat(this.mapRoot, lawnTop, 0, .008, 0, map.cols - .03, map.rows - .03);
    lawn.castShadow = false;
    const contact = paintTexture(64, (context, size) => {
      const radius = size / 2;
      const gradient = context.createRadialGradient(radius, radius, 0, radius, radius, radius);
      gradient.addColorStop(0, "#40584866");
      gradient.addColorStop(.54, "#4058483c");
      gradient.addColorStop(1, "#40584800");
      context.fillStyle = gradient;
      context.fillRect(0, 0, size, size);
    });
    this.flat(this.mapRoot, new THREE.MeshBasicMaterial({
      map: contact, transparent: true, depthWrite: false,
    }), .45, -.88, .48, map.cols * 1.38, map.rows * 1.55);

    const houses = [];
    const water = [];
    const flowers = [];
    const random = randomSource(5837);
    const paths = [0xd4b786, 0xcdb181, 0xdfbf90];
    for (let cell = 0; cell < map.terrain.length; ++cell) {
      const [x, z] = this.coords(cell);
      const tile = map.terrain[cell];
      const col = cell % map.cols;
      const row = Math.floor(cell / map.cols);
      const size = (kind, margin) => {
        const left = col > 0 && map.terrain[cell - 1] === kind ? 0 : margin;
        const right = col + 1 < map.cols && map.terrain[cell + 1] === kind ? 0 : margin;
        const front = row > 0 && map.terrain[cell - map.cols] === kind ? 0 : margin;
        const back = row + 1 < map.rows && map.terrain[cell + map.cols] === kind ? 0 : margin;
        return [x + (left - right) / 2, z + (front - back) / 2, 1 - left - right, 1 - front - back];
      };
      if (tile === "p" || tile === "W") {
        const [xx, zz, width, depth] = size(tile, tile === "W" ? .09 : .16);
        const color = tile === "W" ? 0x55918d : paths[cell % paths.length];
        this.flat(this.mapRoot, this.material(color), xx, .022, zz, width, depth);
        if (tile === "W") {
          const [bx, bz, bw, bd] = size(tile, .018);
          this.flat(this.mapRoot, this.material(0x98af79), bx, .015, bz, bw, bd);
          water.push([x, z]);
        } else {
          for (let p = 0; p < 4; ++p) {
            const edge = .035 + random() * .09;
            this.flat(this.mapRoot, this.material(p % 2 ? 0xb49a70 : 0xead0a2),
              xx + (random() - .5) * width * .78, .025, zz + (random() - .5) * depth * .76, edge, edge * .6);
          }
        }
      } else if (tile === "H") {
        houses.push([x, z]);
      } else if (tile === "T") {
        this.tree(x, z, cell % 4);
        this.fitBox(x, z, 1.35, 1.35, 0, 2.26);
      } else if (tile === "F") {
        this.block(this.mapRoot, 0x9d714e, x - .38, .31, z, .12, .63, .12);
        this.block(this.mapRoot, 0xc69a69, x + .06, .40, z, .88, .12, .08);
        this.block(this.mapRoot, 0xae8259, x + .06, .23, z, .88, .10, .08);
        if (map.terrain[cell + 1] !== "F" || col === map.cols - 1) {
          this.block(this.mapRoot, 0x9d714e, x + .45, .31, z, .12, .63, .12);
        }
      } else if (tile === ".") {
        for (let blade = 0; blade < 4; ++blade) {
          flowers.push([x + random() - .5, z + random() - .5, random()]);
        }
      }
    }
    if (houses.length) {
      const xs = houses.map(([x]) => x);
      const zs = houses.map(([, z]) => z);
      const left = Math.min(...xs), right = Math.max(...xs);
      const front = Math.min(...zs), back = Math.max(...zs);
      const x = (left + right) / 2, z = (front + back) / 2;
      const width = right - left + .76, depth = back - front + .72;
      this.cottage(x, z, width, depth);
      this.fitBox(x, z, width + .38, depth + .36, 0, 2.8);
    }

    const matrix = new THREE.Object3D();
    const tufts = new THREE.InstancedMesh(this.facet, this.material(0xffffff), flowers.length);
    const palette = [0x738857, 0x9ca86a, 0xa7b573, 0xc5c17e, 0xe6d197, 0xc48564];
    const hue = new THREE.Color();
    for (const [i, [x, z, seed]] of flowers.entries()) {
      const flowering = i % 9 === 0;
      matrix.position.set(x, flowering ? .11 : .045, z);
      matrix.scale.set(.027 + seed * .029, flowering ? .079 : .018 + seed * .035, .025 + seed * .022);
      matrix.rotation.set(seed, seed * TAU, seed - .5);
      matrix.updateMatrix();
      tufts.setMatrixAt(i, matrix.matrix);
      hue.setHex(palette[flowering ? 4 + i % 2 : i % 4]);
      tufts.setColorAt(i, hue);
    }
    tufts.receiveShadow = true;
    this.mapRoot.add(tufts);

    this.ripples = [];
    for (const [i, [x, z]] of water.entries()) {
      const material = new THREE.MeshBasicMaterial({color: i % 3 ? 0xbae0cb : 0xf1eed0, transparent: true, depthWrite: false});
      const line = this.flat(this.mapRoot, material, x + (random() - .5) * .38, .028, z + (random() - .5) * .42, .27, .023);
      this.ripples.push({line, scale: .19 + random() * .26, phase: random() * TAU});
      if (i % 4 === 0) {
        const lily = new THREE.Mesh(new THREE.CircleGeometry(.10, 7, .4, TAU - .62), this.material(0x65925e));
        lily.position.set(x - .22, .029, z - .16);
        lily.rotation.x = -HALF_PI;
        this.mapRoot.add(lily);
      }
    }
    this.renderer.shadowMap.needsUpdate = true;
  }

  fitBox(x, z, width, depth, bottom, top) {
    for (const dx of [-width / 2, width / 2]) {
      for (const dz of [-depth / 2, depth / 2]) {
        for (const y of [bottom, top]) this.fitPoints.push(new THREE.Vector3(x + dx, y, z + dz));
      }
    }
  }

  frameCamera(width, height) {
    this.camera.aspect = width / height;
    const cosine = Math.cos(this.angle), sine = Math.sin(this.angle);
    const slope = Math.sin(ALTITUDE), level = Math.cos(ALTITUDE);
    this.outward.set(sine * level, slope, cosine * level);
    this.right.set(cosine, 0, -sine);
    this.up.crossVectors(this.outward, this.right);
    const half = Math.tan(THREE.MathUtils.degToRad(this.camera.fov / 2));
    let distance = 1;
    // Fit the near corners in perspective and leave room for the stage controls.
    for (const point of this.fitPoints) {
      const offset = this.offset.subVectors(point, this.cameraTarget);
      const depth = offset.dot(this.outward);
      distance = Math.max(distance, depth + Math.abs(offset.dot(this.right)) / (half * this.camera.aspect * .89),
        depth + Math.abs(offset.dot(this.up)) / (half * .80));
    }
    this.camera.position.copy(this.cameraTarget).addScaledVector(this.outward, distance);
    this.camera.far = Math.max(150, distance + 30);
    this.camera.lookAt(this.cameraTarget);
    this.camera.updateProjectionMatrix();
    this.compass.style.rotate = `${-this.angle}rad`;
  }

  coords(cell) {
    return [cell % this.map.cols - (this.map.cols - 1) / 2,
      Math.floor(cell / this.map.cols) - (this.map.rows - 1) / 2];
  }

  texture(encoded, drawFrame) {
    if (!this.textures.has(encoded)) {
      const canvas = drawFrame(document.createElement("canvas"), encoded, this.map.edge);
      const texture = new THREE.CanvasTexture(canvas);
      texture.colorSpace = THREE.SRGBColorSpace;
      texture.magFilter = texture.minFilter = THREE.NearestFilter;
      texture.generateMipmaps = false;
      this.textures.set(encoded, texture);
    }
    return this.textures.get(encoded);
  }

  pixelSprite(frames, size, cell, drawFrame, player = false) {
    const textures = frames.map(data => this.texture(data, drawFrame));
    const sprite = new THREE.Sprite(new THREE.SpriteMaterial({
      map: textures[0], toneMapped: false, alphaTest: .20, depthWrite: true,
    }));
    const [x, z] = this.coords(cell);
    sprite.center.set(.5, .17);
    sprite.position.set(x, .13, z);
    sprite.scale.setScalar(size);
    const shadow = new THREE.MeshBasicMaterial({color: 0x405334, opacity: player ? .22 : .18,
      transparent: true, depthWrite: false});
    const footprint = this.flat(this.objects, shadow, x, .031, z, .63, .43);
    if (!this.shadowGeometry) this.shadowGeometry = new THREE.CircleGeometry(.5, 24);
    footprint.geometry = this.shadowGeometry;
    this.objects.add(sprite);
    return {sprite, footprint, textures, cell};
  }

  setMap(map, drawFrame) {
    const newTerrain = this.map?.terrain !== map.terrain;
    this.map = map;
    if (newTerrain) {
      this.buildTerrain(map);
      this.framedAngle = undefined;
    }
    for (const object of this.objects.children) object.material.dispose();
    this.objects.clear();
    this.placements = [];
    const allFrames = new Set(map.player);
    for (let cell = 0; cell < map.cells.length; ++cell) {
      const slot = map.cells[cell];
      if (!slot) continue;
      const frames = map.assets[slot].frames;
      frames.forEach(frame => allFrames.add(frame));
      const placed = this.pixelSprite(frames, 1.19, cell, drawFrame);
      placed.sprite.userData = {slot, cell};
      this.placements.push(placed);
    }
    this.player = this.pixelSprite(map.player, 1.12, 0, drawFrame, true);
    this.pose = undefined;
    for (const [frame, texture] of this.textures) {
      if (allFrames.has(frame)) continue;
      texture.dispose();
      this.textures.delete(frame);
    }
    this.requestFrame();
  }

  setPose(pose) {
    if (this.pose?.cell === pose.cell && this.pose.facing === pose.facing) return;
    const [x, z] = this.coords(pose.cell);
    if (!this.pose || !this.animate || Math.abs(this.player.sprite.position.x - x) + Math.abs(this.player.sprite.position.z - z) > 1.4) {
      this.player.sprite.position.set(x, .13, z);
    }
    this.destination = new THREE.Vector3(x, .13, z);
    this.pose = pose;
    this.player.sprite.material.map = this.player.textures[pose.facing];
    this.requestFrame();
  }

  highlight(slot, cell) {
    for (const marker of this.markers.children) marker.material.dispose();
    this.markers.clear();
    if (!this.markGeometry) this.markGeometry = new THREE.RingGeometry(.37, .41, 36);
    for (const placement of this.placements ?? []) {
      if (placement.sprite.userData.slot !== slot || (cell != null && placement.cell !== cell)) continue;
      const [x, z] = this.coords(placement.cell);
      const ring = new THREE.Mesh(this.markGeometry, new THREE.MeshBasicMaterial({color: 0xffe08d, side: THREE.DoubleSide}));
      ring.rotation.x = -HALF_PI;
      ring.position.set(x, .041, z);
      this.markers.add(ring);
    }
    this.requestFrame();
  }

  pick(x, y) {
    const bounds = this.canvas.getBoundingClientRect();
    const point = new THREE.Vector2(
      (x - bounds.left) / bounds.width * 2 - 1, -(y - bounds.top) / bounds.height * 2 + 1);
    this.raycaster.setFromCamera(point, this.camera);
    const candidates = this.placements.map(({sprite}) => sprite);
    return this.raycaster.intersectObjects(candidates, false)[0]?.object.userData;
  }

  turn(delta) {
    this.targetAngle += delta;
    this.requestFrame();
  }

  reset() {
    const delta = (START_ANGLE - this.targetAngle) % TAU;
    this.turn(delta - Math.round(delta / TAU) * TAU);
  }

  setMotion(enabled) {
    this.animate = enabled;
    this.lastFrame = 0;
    this.requestFrame();
  }

  requestFrame() {
    if (!this.frameId) this.frameId = requestAnimationFrame(time => this.render(time));
  }

  render(now) {
    this.frameId = 0;
    const {clientWidth: width, clientHeight: height} = this.canvas;
    if (!width || !height || !this.map) return;
    const delta = this.lastFrame ? Math.min(.06, (now - this.lastFrame) / 1000) : .016;
    this.lastFrame = now;
    const amount = this.animate ? 1 - Math.exp(-12 * delta) : 1;
    if (this.animate) this.time += delta;
    this.angle = Math.abs(this.angle - this.targetAngle) > .001
      ? THREE.MathUtils.lerp(this.angle, this.targetAngle, amount) : this.targetAngle;
    // Open the lens while keeping the whole island framed on first arrival.
    const previousLens = this.camera.fov;
    this.camera.fov = Math.abs(previousLens - WORLD_LENS) > .02
      ? THREE.MathUtils.lerp(previousLens, WORLD_LENS, this.animate ? 1 - Math.exp(-6.5 * delta) : 1)
      : WORLD_LENS;
    const resized = width !== this.width || height !== this.height;
    if (resized) {
      this.width = width;
      this.height = height;
      this.renderer.setSize(width, height, false);
    }
    if (resized || this.framedAngle !== this.angle || previousLens !== this.camera.fov) {
      this.frameCamera(width, height);
      this.framedAngle = this.angle;
    }

    if (this.pose) {
      const {sprite, footprint} = this.player;
      sprite.position.lerp(this.destination, amount);
      footprint.position.x = sprite.position.x;
      footprint.position.z = sprite.position.z;
    }
    const frame = this.animate ? Math.floor(this.time * 2) % 2 : 0;
    for (const placement of this.placements) {
      placement.sprite.material.map = placement.textures[frame % placement.textures.length];
    }
    for (const {line, scale, phase} of this.ripples) {
      const wave = this.animate ? Math.sin(this.time * 1.8 + phase) : 0;
      line.scale.x = scale * (1 + wave * .22);
      line.material.opacity = .45 + wave * .24;
    }
    this.renderer.render(this.scene, this.camera);
    if (this.animate) this.requestFrame();
  }
}
