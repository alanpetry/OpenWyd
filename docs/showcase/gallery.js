const stills = [
  ["knight", "Entrada na Dungeon"], ["stats", "Ficha e inventário"], ["desert", "Cavaleiro Lugefer"],
  ["ice", "Fortaleza de gelo"], ["lord", "Demon Lord"], ["noatum", "Noatum"], ["inventory", "Equipamentos"],
];
const slides = [...document.querySelectorAll("button.frame img")].map(img => [img.src, img.alt]);
const dlg = document.querySelector("dialog");
const viewer = dlg.querySelector("img");
let current = 0;
for (const [file, caption] of stills) {
  const thumb = document.createElement("button");
  thumb.className = "frame";
  const image = new Image();
  image.alt = caption;
  image.loading = "lazy";
  image.src = "media/" + file + ".jpg";
  thumb.dataset.slide = slides.length;
  slides.push([image.src, caption]);
  thumb.append(image);
  document.querySelector(".photos").append(thumb);
}
function select(n) {
  current = (n + slides.length) % slides.length;
  [viewer.src, viewer.alt] = slides[current];
  dlg.querySelector("span").textContent = viewer.alt;
}
document.querySelectorAll("[data-slide]").forEach(el => {
  el.onclick = () => {
    select(Number(el.dataset.slide));
    dlg.showModal();
  };
});
dlg.querySelector(".close").onclick = () => dlg.close();
dlg.querySelector(".prev").onclick = () => select(current - 1);
dlg.querySelector(".next").onclick = () => select(current + 1);
dlg.addEventListener("click", event => {
  if (event.target === dlg) dlg.close();
});
dlg.addEventListener("keydown", event => {
  if (event.key === "ArrowRight") select(current + 1);
  if (event.key === "ArrowLeft") select(current - 1);
});
