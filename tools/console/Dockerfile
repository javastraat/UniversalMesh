FROM node:20-alpine

WORKDIR /app

COPY package.json ./
RUN npm install --omit=dev

COPY server.js ./
COPY public ./public

RUN mkdir -p /data/fw

ENV PORT=8090
ENV DATA_DIR=/data

EXPOSE 8090

CMD ["node", "server.js"]
